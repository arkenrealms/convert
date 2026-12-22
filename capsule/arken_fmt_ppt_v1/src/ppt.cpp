#include "arken_fmt_ppt_v1/ppt.hpp"
#include "arken_fmt_cfb_v1/cfb.hpp"
#include <algorithm>
#include <array>
#include <map>
#include <new>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace arken::fmt::ppt {
namespace {
namespace doc = arken::document::v1;
using Bytes = std::span<const std::byte>;

struct Abort {
    Error error;
};
[[noreturn]] void Fail(Error error) { throw Abort{error}; }

namespace rt { // [MS-PPT] 2.13.24 RecordType, [MS-ODRAW] record types
enum : std::uint16_t {
    document = 0x3e8, documentAtom = 0x3e9, slide = 0x3ee, slideAtom = 0x3ef, notes = 0x3f0, environment = 0x3f2,
    slidePersist = 0x3f3, mainMaster = 0x3f8, slideShowInfo = 0x3f9, vbaInfo = 0x3ff, vbaInfoAtom = 0x400,
    externalObjects = 0x409, drawing = 0x40c, footerPlaceholder12 = 0x420, list = 0x7d0,
    externalObjectRef = 0xbc1, placeholder = 0xbc3, outlineTextRef = 0xf9e, textHeader = 0xf9f, textChars = 0xfa0,
    styleText = 0xfa1, masterTextStyle = 0xfa3, textBytes = 0xfa8, styleText9 = 0xfac, outlineProps9 = 0xfae,
    outlineHeader9 = 0xfaf, cString = 0xfba, hyperlinkAtom = 0xfd3, hyperlink = 0xfd7, slideNumberField = 0xfd8,
    headersFooters = 0xfd9, headersFootersAtom = 0xfda, textInteractive = 0xfdf, slideList = 0xff0,
    interactive = 0xff2, interactiveAtom = 0xff3, userEdit = 0xff5, currentUser = 0xff6, dateField = 0xff7,
    genericDateField = 0xff8, headerField = 0xff9, footerField = 0xffa, rtfDateField = 0x1015,
    progTags = 0x1388, binaryTag = 0x138a, binaryTagData = 0x138b, persistFull = 0x1771, persistDirectory = 0x1772,
    comment10 = 0x2ee0,
    artGroup = 0xf003, artShape = 0xf004, artDrawing = 0xf002, artShapeAtom = 0xf00a, artProperties = 0xf00b,
    artTextbox = 0xf00d, artChildAnchor = 0xf00f, artClientData = 0xf011, artSecondary = 0xf121, artTertiary = 0xf122
};
}

std::uint8_t U8(Bytes b, std::size_t at) { return std::to_integer<std::uint8_t>(b[at]); }
std::uint16_t U16(Bytes b, std::size_t at) { return static_cast<std::uint16_t>(U8(b, at) | (U8(b, at + 1) << 8)); }
std::uint32_t U32(Bytes b, std::size_t at) { return U16(b, at) | (std::uint32_t(U16(b, at + 2)) << 16); }
std::int32_t I32(Bytes b, std::size_t at) { return static_cast<std::int32_t>(U32(b, at)); }

struct Record {
    std::uint16_t type = 0, instance = 0;
    std::uint8_t version = 0;
    Bytes body;
};

// Sequential field reader for style data; a short read clears `ok` and yields zeros.
struct Fields {
    Bytes data;
    std::size_t at = 0;
    bool ok = true;
    bool take(std::size_t count) {
        if (!ok || data.size() - at < count) {
            ok = false;
            return false;
        }
        at += count;
        return true;
    }
    std::uint16_t u16() { return take(2) ? U16(data, at - 2) : std::uint16_t{0}; }
    std::uint32_t u32() { return take(4) ? U32(data, at - 4) : 0u; }
};

enum class Bullet : std::uint8_t { inherit, off, on };
// TextPFException: only the bullet switch matters for the block model.
Bullet ReadParagraphFormat(Fields& f) {
    const auto masks = f.u32();
    auto bullet = Bullet::inherit;
    if (masks & 0xf) {
        const auto flags = f.u16();
        if (masks & 1) bullet = (flags & 1) ? Bullet::on : Bullet::off;
    }
    for (const unsigned bit : {7u, 4u, 6u}) // bullet character, font, size
        if (masks & (1u << bit)) f.u16();
    if (masks & (1u << 5)) f.u32(); // bullet colour
    for (const unsigned bit : {11u, 12u, 13u, 14u, 8u, 10u, 15u}) // alignment, spacing, margins, default tab
        if (masks & (1u << bit)) f.u16();
    if (masks & (1u << 20)) { // tab stops
        const auto count = f.u16();
        f.take(std::size_t(count) * 4);
    }
    if (masks & (1u << 16)) f.u16();                                    // font alignment
    if (masks & ((1u << 17) | (1u << 18) | (1u << 19))) f.u16();        // wrap flags
    if (masks & (1u << 21)) f.u16();                                    // text direction
    return bullet;
}
struct CharacterFormat {
    bool bold = false, italic = false;
    std::uint8_t extension = 0; // index into StyleTextProp9Atom
};
CharacterFormat ReadCharacterFormat(Fields& f) {
    const auto masks = f.u32();
    CharacterFormat format;
    if (masks & 0xffff) {
        const auto style = f.u16();
        format.bold = (masks & 1) && (style & 1);
        format.italic = (masks & 2) && (style & 2);
        format.extension = static_cast<std::uint8_t>((style >> 10) & 0xf);
    }
    for (const unsigned bit : {16u, 21u, 22u, 23u, 17u}) // fonts, size
        if (masks & (1u << bit)) f.u16();
    if (masks & (1u << 18)) f.u32(); // colour
    if (masks & (1u << 19)) f.u16(); // position
    return format;
}

enum class Field : std::uint8_t { number, date, genericDate, header, footer };
struct LinkRange {
    std::uint32_t begin = 0, end = 0, hyperlink = 0;
};
// One text: a TextHeaderAtom and the records that follow it.
struct TextBody {
    std::uint32_t type = 4;
    Bytes text, style, style9;
    bool wide = false, hasText = false, used = false;
    std::vector<LinkRange> links;
    std::vector<std::pair<std::uint32_t, Field>> fields;
    std::optional<std::uint32_t> pendingLink;
    [[nodiscard]] std::size_t length() const { return wide ? text.size() / 2 : text.size(); }
    [[nodiscard]] char16_t at(std::size_t i) const {
        if (wide) return static_cast<char16_t>(U16(text, i * 2));
        // TextBytesAtom holds the low bytes of UTF-16 units; producers also leave Windows-1252 punctuation.
        static constexpr char16_t high[32] = {0x20ac, 0x81, 0x201a, 0x192, 0x201e, 0x2026, 0x2020, 0x2021,
            0x2c6, 0x2030, 0x160, 0x2039, 0x152, 0x8d, 0x17d, 0x8f, 0x90, 0x2018, 0x2019, 0x201c, 0x201d,
            0x2022, 0x2013, 0x2014, 0x2dc, 0x2122, 0x161, 0x203a, 0x153, 0x9d, 0x17e, 0x178};
        const auto c = U8(text, i);
        return c >= 0x80 && c < 0xa0 ? high[c - 0x80] : static_cast<char16_t>(c);
    }
};
struct SlideEntry {
    std::uint32_t reference = 0, id = 0;
    std::vector<TextBody> texts;
};
// Bullet switch per indent level for each text type; unset levels inherit.
using MasterBullets = std::array<std::array<Bullet, 5>, 9>;

struct Footers {
    bool present = false;
    std::uint16_t flags = 0;
    std::u16string date, header, footer;
};
struct Paragraph {
    doc::BlockKind kind = doc::BlockKind::paragraph;
    std::uint8_t level = 0;
    bool ordered = false;
    std::vector<doc::Run> runs;
};
struct Shape {
    std::uint32_t kind = 0, flags = 0;
    int placeholder = -1;
    bool footerPlaceholder = false, object = false, link = false, table = false, anchored = false;
    std::array<std::int32_t, 4> anchor{};
    Bytes textbox, wordArt;
    std::vector<std::pair<std::uint32_t, Bytes>> tags; // style extensions
};
struct SlideContext {
    SlideEntry* entry = nullptr;
    const MasterBullets* bullets = nullptr;
    const Footers* footers = nullptr;
    std::uint32_t number = 0;
    bool titleSeen = false, notes = false;
    std::vector<doc::Block> title, content;
    std::vector<Paragraph> notesText;
};

bool HasText(const std::vector<doc::Run>& runs) {
    for (const auto& run : runs)
        for (const char c : run.text)
            if (c != ' ' && c != '\t' && c != '\n') return true;
    return false;
}
void AppendUtf8(std::string& out, std::uint32_t c) {
    if (c < 0x80) {
        out.push_back(static_cast<char>(c));
    } else if (c < 0x800) {
        out.push_back(static_cast<char>(0xc0 | (c >> 6)));
        out.push_back(static_cast<char>(0x80 | (c & 63)));
    } else if (c < 0x10000) {
        out.push_back(static_cast<char>(0xe0 | (c >> 12)));
        out.push_back(static_cast<char>(0x80 | ((c >> 6) & 63)));
        out.push_back(static_cast<char>(0x80 | (c & 63)));
    } else {
        out.push_back(static_cast<char>(0xf0 | (c >> 18)));
        out.push_back(static_cast<char>(0x80 | ((c >> 12) & 63)));
        out.push_back(static_cast<char>(0x80 | ((c >> 6) & 63)));
        out.push_back(static_cast<char>(0x80 | (c & 63)));
    }
}

class Reader {
public:
    Reader(Bytes stream, const Options& options, const Limits& limits, Result& result)
        : stream_(stream), options_(options), limits_(limits), out_(result.document), stats_(result.statistics),
          workLimit_(std::uint64_t(stream.size()) * 16 + 65536) {}

    void run(const std::optional<std::vector<std::byte>>& currentUser) {
        readEdits(currentUser);
        Record document;
        if (!recordAt(documentReference_, rt::document, document)) Fail(Error::corrupt_document);
        readDocument(document);
        if (slides_.empty()) Fail(Error::no_slides);
        std::vector<bool> usedReference(persist_.size());
        std::map<std::size_t, bool> usedOffset;
        for (std::size_t i = 0; i < slides_.size(); ++i) {
            auto& entry = slides_[i];
            Record slide;
            if (!recordAt(entry.reference, rt::slide, slide)) Fail(Error::missing_slide);
            // Each slide is stored once; a repeated one would only multiply the output.
            if (usedReference[entry.reference] || !usedOffset.emplace(persist_[entry.reference], true).second)
                Fail(Error::corrupt_document);
            usedReference[entry.reference] = true;
            readSlide(slide, entry, static_cast<std::uint32_t>(i));
        }
        stats_.slides = slides_.size();
    }

private:
    // ---- records and budgets ----
    bool next(Bytes container, std::size_t& at, Record& record) {
        const auto left = container.size() - at;
        if (left == 0) return false;
        if (++records_ > limits_.maximumRecords) Fail(Error::record_limit);
        if (left < 8) Fail(Error::corrupt_record);
        const auto head = U16(container, at);
        record.version = static_cast<std::uint8_t>(head & 15);
        record.instance = static_cast<std::uint16_t>(head >> 4);
        record.type = U16(container, at + 2);
        const std::uint64_t length = U32(container, at + 4);
        if (length > left - 8) Fail(Error::corrupt_record);
        record.body = container.subspan(at + 8, static_cast<std::size_t>(length));
        at += 8 + static_cast<std::size_t>(length);
        return true;
    }
    template <class F> void each(Bytes container, F&& visit) {
        std::size_t at = 0;
        Record record;
        while (next(container, at, record)) visit(record);
    }
    bool at(std::uint64_t offset, Record& record) {
        if (offset >= stream_.size() || stream_.size() - offset < 8) return false;
        const auto length = U32(stream_, static_cast<std::size_t>(offset) + 4);
        if (length > stream_.size() - offset - 8) return false;
        std::size_t position = static_cast<std::size_t>(offset);
        return next(stream_, position, record);
    }
    bool recordAt(std::uint32_t reference, std::uint16_t type, Record& record) {
        return reference < persist_.size() && persist_[reference] != unset && at(persist_[reference], record)
            && record.type == type;
    }
    // Bytes of leaf data interpreted; bounds overlapping structures that a damaged file can describe.
    void work(std::uint64_t bytes) {
        work_ += bytes;
        if (work_ > workLimit_) Fail(Error::record_limit);
    }
    void need(std::uint64_t bytes) {
        model_ += bytes;
        if (model_ > limits_.maximumModelBytes) Fail(Error::model_limit);
    }
    void countBlocks(std::uint64_t count) {
        blocks_ += count;
        if (blocks_ > limits_.maximumBlocks) Fail(Error::block_limit);
    }

    // ---- edit chain and persist directory ----
    bool userEdit(std::uint64_t offset, Record& record) {
        return at(offset, record) && record.type == rt::userEdit && record.body.size() >= 28;
    }
    // Latest UserEditAtom among the top-level records that start before `end`.
    std::optional<std::uint32_t> editBefore(std::uint64_t end) {
        std::optional<std::uint32_t> found;
        std::size_t position = 0;
        while (position < end && stream_.size() - position >= 8) {
            const auto start = position;
            Record record;
            if (!at(position, record)) break;
            position += 8 + record.body.size();
            if (record.type == rt::userEdit && record.body.size() >= 28) found = static_cast<std::uint32_t>(start);
        }
        return found;
    }
    void readEdits(const std::optional<std::vector<std::byte>>& currentUser) {
        std::optional<std::uint32_t> offset;
        if (currentUser && currentUser->size() >= 20) {
            const Bytes user(*currentUser);
            const auto token = U32(user, 12);
            if (U16(user, 2) == rt::currentUser) {
                if (token == 0xf3d1c4dfu) Fail(Error::encrypted);
                if (token == 0xe391c05fu) offset = U32(user, 16);
            }
        }
        Record edit;
        if (!offset || !userEdit(*offset, edit)) {
            offset = editBefore(stream_.size());
            stats_.editChainRepaired = true;
        }
        bool newest = true;
        unsigned repairs = 0;
        while (offset) {
            if (!userEdit(*offset, edit)) Fail(Error::corrupt_edit_chain);
            ++stats_.edits;
            if (edit.body.size() >= 32 && U32(edit.body, 28) != 0) Fail(Error::encrypted);
            if (newest) documentReference_ = U32(edit.body, 16);
            newest = false;
            readDirectory(U32(edit.body, 12));
            const auto previous = U32(edit.body, 8);
            if (previous == 0) break;
            // Saves append, so every link points backwards. A broken link (seen in real files)
            // continues with the nearest earlier edit.
            if (previous < *offset && userEdit(previous, edit)) {
                offset = previous;
            } else {
                if (++repairs > 16) Fail(Error::corrupt_edit_chain);
                stats_.editChainRepaired = true;
                offset = editBefore(*offset);
            }
        }
        if (stats_.edits == 0) Fail(Error::corrupt_edit_chain);
    }
    void readDirectory(std::uint32_t offset) {
        Record directory;
        if (!at(offset, directory) || (directory.type != rt::persistDirectory && directory.type != rt::persistFull))
            Fail(Error::corrupt_edit_chain);
        const auto body = directory.body;
        work(body.size());
        std::size_t position = 0;
        while (body.size() - position >= 4) {
            const auto head = U32(body, position);
            position += 4;
            const std::uint32_t first = head & 0xfffff, count = head >> 20;
            if (count > (body.size() - position) / 4) Fail(Error::corrupt_edit_chain);
            if (persist_.size() < std::size_t(first) + count) persist_.resize(std::size_t(first) + count, unset);
            for (std::uint32_t i = 0; i < count; ++i, position += 4)
                if (persist_[first + i] == unset) persist_[first + i] = U32(body, position); // newest edit wins
        }
        if (position != body.size()) Fail(Error::corrupt_edit_chain);
    }

    // ---- document container ----
    void readDocument(const Record& document) {
        each(document.body, [&](const Record& record) {
            switch (record.type) {
                case rt::documentAtom:
                    if (record.body.size() >= 34) firstNumber_ = U16(record.body, 32);
                    break;
                case rt::environment:
                    each(record.body, [&](const Record& child) {
                        if (child.type == rt::masterTextStyle) readMasterStyle(child, defaults_);
                    });
                    break;
                case rt::externalObjects: readHyperlinks(record.body); break;
                case rt::headersFooters:
                    if (record.instance == 3) readFooters(record.body, documentFooters_);
                    break;
                case rt::slideList:
                    readSlideList(record.body, record.instance == 0 ? slides_ : record.instance == 1 ? masters_ : notes_,
                        record.instance == 0);
                    break;
                case rt::list: readDocumentLists(record.body); break;
                default: break;
            }
        });
        for (std::size_t i = 0; i < notes_.size(); ++i) noteById_.emplace(notes_[i].id, i);
        for (std::size_t i = 0; i < masters_.size(); ++i) masterById_.emplace(masters_[i].id, i);
        // Numbered-list data for outline text lives apart from the text.
        std::map<std::uint32_t, std::size_t> byId;
        for (std::size_t i = 0; i < slides_.size(); ++i) byId.emplace(slides_[i].id, i);
        for (const auto& extension : outline9_) {
            const auto found = byId.find(extension.slide);
            if (found == byId.end()) continue;
            auto& texts = slides_[found->second].texts;
            if (extension.index < texts.size() && texts[extension.index].type == extension.type)
                texts[extension.index].style9 = extension.style;
        }
    }
    void readSlideList(Bytes body, std::vector<SlideEntry>& entries, bool slides) {
        each(body, [&](const Record& record) {
            if (record.type == rt::slidePersist) {
                if (record.body.size() < 16) Fail(Error::corrupt_document);
                if (slides && entries.size() >= limits_.maximumSlides) Fail(Error::slide_limit);
                need(sizeof(SlideEntry));
                SlideEntry entry;
                entry.reference = U32(record.body, 0);
                entry.id = U32(record.body, 12);
                entries.push_back(std::move(entry));
            } else if (!entries.empty()) {
                feed(entries.back().texts, record);
            }
        });
    }
    void readHyperlinks(Bytes body) {
        each(body, [&](const Record& record) {
            if (record.type != rt::hyperlink) return;
            std::optional<std::uint32_t> id;
            std::string target, location;
            each(record.body, [&](const Record& child) {
                if (child.type == rt::hyperlinkAtom && child.body.size() >= 4) id = U32(child.body, 0);
                if (child.type == rt::cString && child.instance == 1) target = plain(child.body);
                if (child.type == rt::cString && child.instance == 3) location = plain(child.body);
            });
            if (!id) return;
            if (!target.empty() && !location.empty() && target.find('#') == std::string::npos) target += "#" + location;
            need(sizeof(std::string) + 48 + target.size());
            hyperlinks_.emplace(*id, std::move(target)); // empty: a jump inside the presentation
        });
    }
    std::string plain(Bytes text) {
        work(text.size());
        std::string out;
        for (std::size_t i = 0; i + 1 < text.size(); i += 2) {
            const auto c = unit(text.size() / 2, i / 2, [&](std::size_t k) { return static_cast<char16_t>(U16(text, k * 2)); });
            if (c.second > 1) i += 2;
            if (c.first >= 0x20 && c.first != 0x7f) AppendUtf8(out, c.first);
        }
        return out;
    }
    void readFooters(Bytes body, Footers& footers) {
        footers.present = true;
        each(body, [&](const Record& record) {
            if (record.type == rt::headersFootersAtom && record.body.size() >= 4) footers.flags = U16(record.body, 2);
            if (record.type != rt::cString || record.instance > 2) return;
            work(record.body.size());
            need(record.body.size());
            std::u16string text;
            for (std::size_t i = 0; i + 1 < record.body.size(); i += 2) text.push_back(static_cast<char16_t>(U16(record.body, i)));
            (record.instance == 0 ? footers.date : record.instance == 1 ? footers.header : footers.footer) = std::move(text);
        });
    }
    // Calls visit(data) for each programmable binary tag with this name ("___PPT9", "___PPT10").
    template <class F> void binaryTags(Bytes tags, std::string_view wanted, F&& visit) {
        each(tags, [&](const Record& tag) {
            if (tag.type != rt::binaryTag) return;
            bool match = false;
            each(tag.body, [&](const Record& child) {
                if (child.type == rt::cString) {
                    match = child.body.size() == wanted.size() * 2;
                    for (std::size_t i = 0; match && i < wanted.size(); ++i)
                        match = U16(child.body, i * 2) == static_cast<unsigned char>(wanted[i]);
                } else if (child.type == rt::binaryTagData && match) {
                    visit(child.body);
                }
            });
        });
    }
    void readDocumentLists(Bytes body) {
        each(body, [&](const Record& record) {
            if (record.type == rt::vbaInfo) {
                each(record.body, [&](const Record& child) {
                    if (child.type == rt::vbaInfoAtom && child.body.size() >= 8 && U32(child.body, 4) != 0)
                        stats_.macrosDropped = true;
                });
            } else if (record.type == rt::progTags) {
                binaryTags(record.body, "___PPT9", [&](Bytes data) {
                    each(data, [&](const Record& container) {
                        if (container.type != rt::outlineProps9) return;
                        Outline9 current;
                        bool open = false;
                        each(container.body, [&](const Record& child) {
                            if (child.type == rt::outlineHeader9 && child.body.size() >= 8) {
                                current.slide = U32(child.body, 0);
                                current.type = U32(child.body, 4);
                                current.index = child.instance;
                                open = true;
                            } else if (child.type == rt::styleText9 && open) {
                                need(sizeof(Outline9));
                                current.style = child.body;
                                outline9_.push_back(current);
                                open = false;
                            }
                        });
                    });
                });
            }
        });
    }
    void readMasterStyle(const Record& record, MasterBullets& bullets) {
        if (record.instance >= bullets.size()) return;
        work(record.body.size());
        Fields f{record.body};
        const auto levels = f.u16();
        for (unsigned i = 0; i < levels && i < 5 && f.ok; ++i) {
            const unsigned level = record.instance >= 5 ? f.u16() : i;
            const auto bullet = ReadParagraphFormat(f);
            ReadCharacterFormat(f);
            if (f.ok && level < 5) bullets[record.instance][level] = bullet;
        }
        if (!f.ok) ++stats_.damagedStyles;
    }
    static Bullet inherited(const MasterBullets& bullets, std::uint32_t type, unsigned level) {
        // Centred, half and quarter bodies refine body text; a centred title refines the title.
        const std::uint32_t base = type == 5 || type == 7 || type == 8 ? 1u : type == 6 ? 0u : type;
        for (const auto candidate : {type, base})
            for (unsigned i = level + 1; i-- > 0;)
                if (candidate < bullets.size() && bullets[candidate][i] != Bullet::inherit) return bullets[candidate][i];
        return Bullet::inherit;
    }
    const MasterBullets* mastersFor(std::uint32_t id) {
        const auto cached = bulletsByMaster_.find(id);
        if (cached != bulletsByMaster_.end()) return &cached->second;
        auto bullets = defaults_;
        auto current = id;
        for (int hop = 0; hop < 4; ++hop) { // slide -> title master -> main master
            const auto found = masterById_.find(current);
            if (found == masterById_.end()) break;
            Record master;
            const auto reference = masters_[found->second].reference;
            if (recordAt(reference, rt::mainMaster, master)) {
                each(master.body, [&](const Record& child) {
                    if (child.type == rt::masterTextStyle) readMasterStyle(child, bullets);
                });
                break;
            }
            if (!recordAt(reference, rt::slide, master)) break;
            std::size_t position = 0;
            Record atom;
            if (!next(master.body, position, atom) || atom.type != rt::slideAtom || atom.body.size() < 16) break;
            current = U32(atom.body, 12);
        }
        need(sizeof(MasterBullets) + 64);
        return &bulletsByMaster_.emplace(id, bullets).first->second;
    }

    // ---- text records ----
    void feed(std::vector<TextBody>& texts, const Record& record) {
        if (record.type == rt::textHeader) {
            need(sizeof(TextBody));
            TextBody body;
            if (record.body.size() >= 4) body.type = U32(record.body, 0);
            texts.push_back(std::move(body));
            return;
        }
        if (texts.empty()) {
            if (record.type != rt::textChars && record.type != rt::textBytes) return;
            need(sizeof(TextBody));
            texts.emplace_back(); // text without a header: treat as "other" text
        }
        auto& body = texts.back();
        const auto field = [&](Field kind) {
            if (record.body.size() < 4) return;
            need(16);
            body.fields.push_back({U32(record.body, 0), kind});
        };
        switch (record.type) {
            case rt::textChars:
            case rt::textBytes:
            case rt::cString:
                if (record.type == rt::cString && (body.hasText || record.instance != 0)) break;
                if (body.hasText) { // a second text without its own header
                    need(sizeof(TextBody));
                    const auto type = body.type;
                    texts.emplace_back();
                    texts.back().type = type;
                }
                texts.back().text = record.body;
                texts.back().wide = record.type != rt::textBytes;
                texts.back().hasText = true;
                break;
            case rt::styleText: body.style = record.body; break;
            case rt::slideNumberField: field(Field::number); break;
            case rt::dateField:
            case rt::rtfDateField: field(Field::date); break;
            case rt::genericDateField: field(Field::genericDate); break;
            case rt::headerField: field(Field::header); break;
            case rt::footerField: field(Field::footer); break;
            case rt::interactive:
                body.pendingLink.reset();
                if (record.instance == 0) body.pendingLink = hyperlinkOf(record.body);
                break;
            case rt::textInteractive:
                if (record.instance == 0 && body.pendingLink && record.body.size() >= 8) {
                    need(sizeof(LinkRange));
                    body.links.push_back({U32(record.body, 0), U32(record.body, 4), *body.pendingLink});
                }
                body.pendingLink.reset();
                break;
            default: break;
        }
    }
    std::optional<std::uint32_t> hyperlinkOf(Bytes interactive) {
        std::optional<std::uint32_t> id;
        each(interactive, [&](const Record& child) {
            if (child.type == rt::interactiveAtom && child.body.size() >= 16 && U8(child.body, 8) == 4)
                id = U32(child.body, 4);
        });
        return id;
    }

    // One code point and the number of units it used.
    template <class F> std::pair<std::uint32_t, unsigned> unit(std::size_t length, std::size_t i, F&& get) {
        const char16_t c = get(i);
        if (c >= 0xd800 && c < 0xdc00 && i + 1 < length) {
            const char16_t low = get(i + 1);
            if (low >= 0xdc00 && low < 0xe000)
                return {0x10000u + ((std::uint32_t(c) - 0xd800u) << 10) + (std::uint32_t(low) - 0xdc00u), 2u};
        }
        if (c >= 0xd800 && c < 0xe000) {
            ++stats_.charactersRepaired;
            return {0xfffdu, 1u};
        }
        return {c, 1u};
    }

    // StyleTextProp9Atom: true for every entry that turns on automatic numbering.
    std::vector<bool> readStyle9(Bytes data) {
        std::vector<bool> numbered;
        work(data.size());
        Fields f{data};
        while (f.ok && f.at < data.size() && numbered.size() < 16) { // the text refers to them by a 4-bit index
            const auto paragraph = f.u32();
            if (paragraph & (1u << 23)) f.u16();
            bool number = false;
            if (paragraph & (1u << 25)) number = f.u16() != 0;
            if (paragraph & (1u << 24)) f.u32();
            if (f.u32() & (1u << 20)) f.u32(); // character extension
            const auto special = f.u32();
            for (const unsigned bit : {0u, 1u, 2u, 6u})
                if (special & (1u << bit)) f.u16();
            if (special & (1u << 5)) f.u32();
            if (special & (1u << 9)) {
                const auto count = f.u32();
                f.take(std::size_t(count) * 4);
            }
            if (f.ok) numbered.push_back(number);
        }
        if (!f.ok) ++stats_.damagedStyles;
        return numbered;
    }

    std::vector<Paragraph> paragraphs(TextBody& body, SlideContext& slide) {
        struct ParagraphRun {
            std::uint64_t end;
            std::uint8_t level;
            Bullet bullet;
        };
        struct CharacterRun {
            std::uint64_t end;
            CharacterFormat format;
        };
        std::vector<Paragraph> out;
        const std::size_t length = body.length();
        work(body.text.size() + body.style.size());
        if (length == 0) return out;
        std::vector<ParagraphRun> paragraphRuns;
        std::vector<CharacterRun> characterRuns;
        if (!body.style.empty()) {
            need(body.style.size() * 4); // at least 8 bytes of source per run
            Fields f{body.style};
            for (std::uint64_t covered = 0; covered <= length && f.at < f.data.size() && f.ok;) {
                const auto count = f.u32();
                const auto level = f.u16();
                const auto bullet = ReadParagraphFormat(f);
                if (!f.ok) break;
                covered += count;
                paragraphRuns.push_back({covered, static_cast<std::uint8_t>(std::min<unsigned>(level, 4)), bullet});
            }
            for (std::uint64_t covered = 0; covered <= length && f.at < f.data.size() && f.ok;) {
                const auto count = f.u32();
                const auto format = ReadCharacterFormat(f);
                if (!f.ok) break;
                covered += count;
                characterRuns.push_back({covered, format});
            }
            if (!f.ok) ++stats_.damagedStyles;
        }
        std::vector<bool> numbered;
        if (!body.style9.empty()) numbered = readStyle9(body.style9);
        std::stable_sort(body.links.begin(), body.links.end(), [](const auto& a, const auto& b) { return a.begin < b.begin; });
        std::stable_sort(body.fields.begin(), body.fields.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        std::vector<bool> linkCounted(body.links.size());

        std::size_t paragraphRun = 0, characterRun = 0, link = 0, field = 0;
        const bool bodyText = body.type == 1 || body.type == 5 || body.type == 7 || body.type == 8;
        bool open = false;
        Paragraph current;
        const auto begin = [&](std::size_t i) {
            need(sizeof(Paragraph) + sizeof(doc::Block));
            current = Paragraph{};
            open = true;
            while (paragraphRun < paragraphRuns.size() && paragraphRuns[paragraphRun].end <= i) ++paragraphRun;
            auto bullet = Bullet::inherit;
            if (paragraphRun < paragraphRuns.size()) {
                current.level = paragraphRuns[paragraphRun].level;
                bullet = paragraphRuns[paragraphRun].bullet;
            }
            if (bullet == Bullet::inherit && slide.bullets) bullet = inherited(*slide.bullets, body.type, current.level);
            if (bullet == Bullet::inherit) bullet = bodyText ? Bullet::on : Bullet::off;
            while (characterRun < characterRuns.size() && characterRuns[characterRun].end <= i) ++characterRun;
            if (bullet != Bullet::on) {
                current.level = 0;
                return;
            }
            current.kind = doc::BlockKind::list_item;
            if (characterRun < characterRuns.size()) {
                const auto index = characterRuns[characterRun].format.extension;
                current.ordered = index < numbered.size() && numbered[index];
            }
        };
        const auto finish = [&] {
            if (HasText(current.runs)) out.push_back(std::move(current));
            open = false;
        };
        const std::string* runTarget = nullptr; // of the last run
        const auto append = [&](std::uint32_t c, bool bold, bool italic, const std::string* target) {
            auto& runs = current.runs;
            // Targets can be long: compare them only where the link changes, and charge for it.
            bool sameTarget = target == runTarget;
            if (!sameTarget && target && runTarget && !runs.empty()) {
                need(target->size());
                sameTarget = *target == *runTarget;
            }
            runTarget = target;
            if (runs.empty() || runs.back().bold != bold || runs.back().italic != italic || !sameTarget) {
                need(sizeof(doc::Run) * 2 + (target ? target->size() : 0));
                doc::Run run;
                run.bold = bold;
                run.italic = italic;
                if (target) run.link = *target;
                runs.push_back(std::move(run));
            }
            AppendUtf8(runs.back().text, c);
        };
        need(std::uint64_t(length) * 4);
        for (std::size_t i = 0; i < length;) {
            if (!open) begin(i);
            const auto c = unit(length, i, [&](std::size_t k) { return body.at(k); });
            if (c.first == 0x0d) {
                finish();
                ++i;
                continue;
            }
            while (characterRun < characterRuns.size() && characterRuns[characterRun].end <= i) ++characterRun;
            CharacterFormat format;
            if (characterRun < characterRuns.size()) format = characterRuns[characterRun].format;
            const std::string* target = nullptr;
            while (link < body.links.size() && body.links[link].end <= i) ++link;
            if (link < body.links.size() && body.links[link].begin <= i) {
                const auto found = hyperlinks_.find(body.links[link].hyperlink);
                if (found != hyperlinks_.end() && !found->second.empty()) target = &found->second;
                if (!linkCounted[link]) ++(target ? stats_.links : stats_.internalLinksDropped);
                linkCounted[link] = true;
            }
            while (field < body.fields.size() && body.fields[field].first < i) ++field;
            if (field < body.fields.size() && body.fields[field].first == i && c.first == '*') {
                const auto value = fieldText(body.fields[field].second, slide);
                need(value.size() * 4); // each field repeats the stored text
                for (std::size_t k = 0; k < value.size();) {
                    const auto part = unit(value.size(), k, [&](std::size_t at) { return value[at]; });
                    if (printable(part.first)) append(part.first, format.bold, format.italic, target);
                    else ++stats_.charactersDropped;
                    k += part.second;
                }
            } else if (c.first == 0x0b || c.first == 0x0a) {
                append('\n', format.bold, format.italic, target);
            } else if (!printable(c.first)) {
                ++stats_.charactersDropped;
            } else {
                append(c.first, format.bold, format.italic, target);
            }
            i += c.second;
        }
        if (open) finish();
        return out;
    }
    static bool printable(std::uint32_t c) {
        return (c >= 0x20 || c == 0x09) && (c < 0x7f || c >= 0xa0) && c != 0xfffe && c != 0xffff;
    }
    std::u16string fieldText(Field field, const SlideContext& slide) {
        const auto& footers = *slide.footers;
        if (field == Field::number) {
            std::u16string digits;
            for (const char c : std::to_string(slide.number)) digits.push_back(static_cast<char16_t>(c));
            return digits;
        }
        if (field == Field::header) return footers.header;
        if (field == Field::footer) return footers.footer;
        if (field == Field::genericDate && !footers.date.empty()) return footers.date;
        ++stats_.dateFieldsDropped; // "now" has no stored value
        return {};
    }

    // ---- shapes ----
    void readProperties(const Record& record, Shape& shape) {
        const std::size_t table = std::size_t(record.instance) * 6;
        if (table > record.body.size()) Fail(Error::corrupt_record);
        work(table);
        std::uint64_t complex = table;
        for (std::size_t i = 0; i < table; i += 6) {
            const auto id = U16(record.body, i);
            const auto value = U32(record.body, i + 2);
            if ((id & 0x3fff) == 0x39f && (value & 1)) shape.table = true;
            if (!(id & 0x8000)) continue;
            if (complex + value > record.body.size()) break; // later complex values are unreachable
            if ((id & 0x3fff) == 0xc0)
                shape.wordArt = record.body.subspan(static_cast<std::size_t>(complex), value);
            complex += value;
        }
    }
    Shape readShape(Bytes body) {
        Shape shape;
        each(body, [&](const Record& record) {
            switch (record.type) {
                case rt::artShapeAtom:
                    shape.kind = record.instance;
                    if (record.body.size() >= 8) shape.flags = U32(record.body, 4);
                    break;
                case rt::artProperties:
                case rt::artSecondary:
                case rt::artTertiary: readProperties(record, shape); break;
                case rt::artChildAnchor:
                    if (record.body.size() >= 16) {
                        shape.anchored = true;
                        for (std::size_t i = 0; i < 4; ++i) shape.anchor[i] = I32(record.body, i * 4);
                    }
                    break;
                case rt::artTextbox: shape.textbox = record.body; break;
                case rt::artClientData:
                    each(record.body, [&](const Record& child) {
                        if (child.type == rt::placeholder && child.body.size() >= 5) {
                            shape.placeholder = U8(child.body, 4);
                            if (shape.placeholder >= 7 && shape.placeholder <= 10) shape.footerPlaceholder = true;
                        } else if (child.type == rt::footerPlaceholder12 && !child.body.empty()) {
                            const auto id = U8(child.body, 0);
                            if (id >= 7 && id <= 10) shape.footerPlaceholder = true;
                        } else if (child.type == rt::externalObjectRef) {
                            shape.object = true;
                        } else if (child.type == rt::interactive && child.instance == 0) {
                            shape.link = hyperlinkOf(child.body).has_value();
                        } else if (child.type == rt::progTags) {
                            binaryTags(child.body, "___PPT9", [&](Bytes data) {
                                each(data, [&](const Record& extension) {
                                    if (extension.type != rt::styleText9) return;
                                    need(sizeof(shape.tags[0]));
                                    shape.tags.push_back({extension.instance, extension.body});
                                });
                            });
                        }
                    });
                    break;
                default: break;
            }
        });
        return shape;
    }
    // The shape's paragraphs; `type` receives the first text's type, -1 when there is no text.
    std::vector<Paragraph> shapeText(const Shape& shape, SlideContext& slide, int& type) {
        std::vector<Paragraph> out;
        type = -1;
        const auto add = [&](TextBody& body) {
            if (type < 0) type = static_cast<int>(std::min<std::uint32_t>(body.type, 99));
            auto more = paragraphs(body, slide);
            for (auto& paragraph : more) out.push_back(std::move(paragraph));
        };
        std::vector<TextBody> texts;
        each(shape.textbox, [&](const Record& record) {
            if (record.type == rt::outlineTextRef) {
                const auto index = record.body.size() >= 4 ? U32(record.body, 0) : 0xffffffffu;
                if (slide.entry && index < slide.entry->texts.size() && !slide.entry->texts[index].used) {
                    auto& body = slide.entry->texts[index];
                    body.used = true;
                    if (body.style9.empty() && !shape.tags.empty()) body.style9 = shape.tags.front().second;
                    add(body);
                }
            } else {
                feed(texts, record);
            }
        });
        for (std::size_t i = 0; i < texts.size(); ++i) {
            if (!shape.tags.empty()) texts[i].style9 = shape.tags[std::min(i, shape.tags.size() - 1)].second;
            add(texts[i]);
        }
        if (out.empty() && !shape.wordArt.empty()) {
            TextBody body;
            body.text = shape.wordArt;
            while (body.text.size() >= 2 && U16(body.text, body.text.size() - 2) == 0) body.text = body.text.first(body.text.size() - 2);
            body.wide = body.hasText = true;
            add(body);
            if (!out.empty()) ++stats_.wordArt;
        }
        return out;
    }
    void push(std::vector<doc::Block>& target, doc::Block&& block) {
        countBlocks(1);
        need(sizeof(doc::Block));
        target.push_back(std::move(block));
    }
    // All paragraphs as one run list.
    static std::vector<doc::Run> join(std::vector<Paragraph>&& paragraphs, char separator) {
        std::vector<doc::Run> runs;
        for (auto& paragraph : paragraphs) {
            if (!runs.empty()) runs.back().text.push_back(separator);
            for (auto& run : paragraph.runs) runs.push_back(std::move(run));
        }
        return runs;
    }
    void emit(std::vector<Paragraph>&& found, bool title, SlideContext& slide) {
        if (found.empty()) return;
        if (title) {
            doc::Block block;
            block.kind = doc::BlockKind::heading;
            block.level = 2;
            block.runs = join(std::move(found), ' ');
            for (auto& run : block.runs)
                for (auto& c : run.text)
                    if (c == '\n') c = ' ';
            // The first title leads the slide whatever its position in the drawing order.
            push(slide.titleSeen ? slide.content : slide.title, std::move(block));
            slide.titleSeen = true;
            return;
        }
        for (auto& paragraph : found) {
            doc::Block block;
            block.kind = paragraph.kind;
            block.level = paragraph.level;
            block.ordered = paragraph.ordered;
            block.runs = std::move(paragraph.runs);
            push(slide.content, std::move(block));
        }
    }
    static bool isTitle(int placeholder, int type) {
        return placeholder == 13 || placeholder == 15 || placeholder == 17 || type == 0 || type == 6;
    }
    void countDropped(const Shape& shape) {
        if (shape.object) ++stats_.objectsDropped;
        else if (shape.kind == 75) ++stats_.picturesDropped;
        if (shape.link) ++stats_.shapeLinksDropped;
    }
    void visitShape(Bytes body, SlideContext& slide) {
        const auto shape = readShape(body);
        if (shape.flags & 8) {
            ++stats_.deletedShapesSkipped;
            return;
        }
        if (slide.notes) {
            if (shape.footerPlaceholder) return;
            int type = -1;
            auto found = shapeText(shape, slide, type);
            for (auto& paragraph : found) slide.notesText.push_back(std::move(paragraph));
            return;
        }
        countDropped(shape);
        if (shape.footerPlaceholder) {
            ++stats_.footerPlaceholdersDropped;
            return;
        }
        int type = -1;
        auto found = shapeText(shape, slide, type);
        emit(std::move(found), isTitle(shape.placeholder, type), slide);
    }
    void visitGroup(Bytes body, SlideContext& slide, unsigned depth) {
        if (depth > limits_.maximumDepth) Fail(Error::nesting_limit);
        std::vector<Bytes> shapes;
        bool first = true, table = false, nested = false;
        each(body, [&](const Record& record) {
            if (record.type == rt::artShape) {
                if (first) { // the group's own shape
                    table = readShape(record.body).table;
                } else if (table) {
                    need(sizeof(Bytes) * 2);
                    shapes.push_back(record.body);
                } else {
                    visitShape(record.body, slide);
                }
                first = false;
            } else if (record.type == rt::artGroup) {
                nested = true;
                visitGroup(record.body, slide, depth + 1);
                first = false;
            }
        });
        if (shapes.empty()) return;
        if (nested || slide.notes || !emitTable(shapes, slide))
            for (const auto shape : shapes) visitShape(shape, slide);
    }
    bool emitTable(const std::vector<Bytes>& shapes, SlideContext& slide) {
        struct CellShape {
            Shape shape;
            std::size_t row = 0, column = 0;
        };
        std::vector<CellShape> cells;
        std::vector<std::int32_t> tops, lefts;
        for (const auto bytes : shapes) {
            need(sizeof(CellShape) * 2);
            auto shape = readShape(bytes);
            if (shape.kind == 20 || (shape.flags & 8)) continue; // border line
            if (!shape.anchored) return false;
            tops.push_back(shape.anchor[1]);
            lefts.push_back(shape.anchor[0]);
            cells.push_back({std::move(shape)});
        }
        if (cells.empty()) return true;
        const auto unique = [](std::vector<std::int32_t>& values) {
            std::sort(values.begin(), values.end());
            values.erase(std::unique(values.begin(), values.end()), values.end());
        };
        unique(tops);
        unique(lefts);
        const auto total = std::uint64_t(tops.size()) * lefts.size();
        countBlocks(total);
        need(total * sizeof(doc::Cell));
        doc::Block block;
        block.kind = doc::BlockKind::table;
        block.rows.assign(tops.size(), doc::Row(lefts.size()));
        bool any = false;
        for (const auto& cell : cells) {
            countDropped(cell.shape);
            const auto row = std::lower_bound(tops.begin(), tops.end(), cell.shape.anchor[1]) - tops.begin();
            const auto column = std::lower_bound(lefts.begin(), lefts.end(), cell.shape.anchor[0]) - lefts.begin();
            int type = -1;
            auto runs = join(shapeText(cell.shape, slide, type), ' ');
            if (runs.empty()) continue;
            any = true;
            auto& target = block.rows[static_cast<std::size_t>(row)][static_cast<std::size_t>(column)];
            if (!target.empty()) target.back().text.push_back(' ');
            for (auto& run : runs) target.push_back(std::move(run));
        }
        if (!any) return true;
        ++stats_.tables;
        push(slide.content, std::move(block));
        return true;
    }
    void readDrawing(Bytes body, SlideContext& slide) {
        each(body, [&](const Record& drawing) {
            if (drawing.type != rt::artDrawing) return;
            each(drawing.body, [&](const Record& record) {
                if (record.type == rt::artGroup) visitGroup(record.body, slide, 1);
                else if (record.type == rt::artShape) visitShape(record.body, slide); // background
            });
        });
    }

    // ---- slides ----
    void readSlide(const Record& record, SlideEntry& entry, std::uint32_t index) {
        SlideContext slide;
        slide.entry = &entry;
        slide.number = firstNumber_ + index;
        std::uint32_t notesId = 0, masterId = 0;
        Footers own;
        // Facts that the drawing depends on first, whatever the record order.
        each(record.body, [&](const Record& child) {
            if (child.type == rt::slideAtom && child.body.size() >= 20) {
                masterId = U32(child.body, 12);
                notesId = U32(child.body, 16);
            } else if (child.type == rt::headersFooters) {
                readFooters(child.body, own);
            } else if (child.type == rt::slideShowInfo && child.body.size() >= 12 && (U16(child.body, 10) & 4)) {
                ++stats_.hiddenSlides;
            } else if (child.type == rt::progTags) {
                binaryTags(child.body, "___PPT10", [&](Bytes data) {
                    each(data, [&](const Record& extension) {
                        if (extension.type == rt::comment10) ++stats_.commentsDropped;
                    });
                });
            }
        });
        slide.bullets = mastersFor(masterId);
        slide.footers = own.present ? &own : &documentFooters_;
        if (((slide.footers->flags & 0x20) && !slide.footers->footer.empty())
            || ((slide.footers->flags & 0x10) && !slide.footers->header.empty()))
            ++stats_.slideFootersDropped;
        each(record.body, [&](const Record& child) {
            if (child.type == rt::drawing) readDrawing(child.body, slide);
        });
        // Outline text that no shape refers to is still slide content.
        for (auto& body : entry.texts) {
            if (body.used) continue;
            body.used = true;
            auto found = paragraphs(body, slide);
            if (found.empty()) continue;
            ++stats_.unplacedOutlineTexts;
            emit(std::move(found), isTitle(-1, static_cast<int>(std::min<std::uint32_t>(body.type, 99))), slide);
        }

        doc::Block heading;
        heading.kind = doc::BlockKind::heading;
        heading.level = 1;
        heading.runs.emplace_back();
        heading.runs.back().text = "Slide " + std::to_string(index + 1);
        need(sizeof(doc::Run));
        push(out_.blocks, std::move(heading));
        for (auto& block : slide.title) out_.blocks.push_back(std::move(block));
        for (auto& block : slide.content) out_.blocks.push_back(std::move(block));
        if (notesId != 0) readNotes(notesId, slide);
    }
    void readNotes(std::uint32_t id, const SlideContext& owner) {
        if (!options_.includeNotes) {
            ++stats_.notesDropped;
            return;
        }
        const auto found = noteById_.find(id);
        Record record;
        if (found == noteById_.end() || !recordAt(notes_[found->second].reference, rt::notes, record))
            Fail(Error::missing_slide);
        auto entry = std::move(notes_[found->second]);
        noteById_.erase(found); // a notes page belongs to one slide
        SlideContext notes;
        notes.entry = &entry;
        notes.footers = owner.footers;
        notes.number = owner.number;
        notes.notes = true;
        each(record.body, [&](const Record& child) {
            if (child.type == rt::drawing) readDrawing(child.body, notes);
        });
        for (auto& body : entry.texts) {
            if (body.used) continue;
            auto more = paragraphs(body, notes);
            for (auto& paragraph : more) notes.notesText.push_back(std::move(paragraph));
        }
        auto text = join(std::move(notes.notesText), '\n');
        if (!HasText(text)) return;
        doc::Block block;
        need(sizeof(doc::Run) * 2 + 8);
        doc::Run label;
        label.text = "Notes:";
        label.bold = true;
        doc::Run space;
        space.text = " ";
        block.runs.push_back(std::move(label));
        block.runs.push_back(std::move(space));
        for (auto& run : text) block.runs.push_back(std::move(run));
        push(out_.blocks, std::move(block));
        ++stats_.notesIncluded;
    }

    struct Outline9 {
        std::uint32_t slide = 0, type = 0, index = 0;
        Bytes style;
    };
    static constexpr std::uint32_t unset = 0xffffffffu;
    Bytes stream_;
    const Options& options_;
    const Limits& limits_;
    doc::Document& out_;
    Statistics& stats_;
    std::uint64_t workLimit_, work_ = 0, records_ = 0, model_ = 0, blocks_ = 0;
    std::vector<std::uint32_t> persist_; // persist identifier -> stream offset
    std::uint32_t documentReference_ = 0, firstNumber_ = 1;
    std::vector<SlideEntry> slides_, masters_, notes_;
    std::map<std::uint32_t, std::size_t> noteById_, masterById_;
    std::map<std::uint32_t, std::string> hyperlinks_;
    std::map<std::uint32_t, MasterBullets> bulletsByMaster_;
    std::vector<Outline9> outline9_;
    MasterBullets defaults_{};
    Footers documentFooters_;
};

Error ContainerError(cfb::Error error) {
    if (error == cfb::Error::truncated) return Error::truncated;
    return error == cfb::Error::allocation_failed ? Error::allocation_failed : Error::invalid_container;
}
constexpr std::string_view documentStream = "PowerPoint Document", dualStorage = "PP97_DUALSTORAGE";
} // namespace

Result Extract(Bytes source, const Options& options, const Limits& limits) noexcept {
    Result result;
    const auto fail = [&](Error error) {
        result.error = error;
        result.document.blocks.clear();
        result.statistics = {};
        return std::move(result);
    };
    try {
        if (source.size() > limits.maximumSourceBytes) return fail(Error::source_limit);
        if (!cfb::HasSignature(source)) {
            const bool zip = source.size() >= 4 && U32(source, 0) == 0x04034b50u;
            return fail(zip ? Error::open_xml_package : Error::not_compound_file);
        }
        cfb::Limits bounded;
        bounded.maximumSourceBytes = limits.maximumSourceBytes;
        bounded.maximumStreamBytes = limits.maximumModelBytes;
        const auto opened = cfb::Open(source, bounded);
        if (!opened) return fail(ContainerError(opened.error));
        const auto& file = opened.file;
        if (file.contains("EncryptedPackage")) return fail(Error::encrypted);
        // PowerPoint 95 & 97 files keep the 97 presentation in its own storage.
        std::uint32_t base = 0;
        if (const auto dual = file.find(dualStorage); dual != cfb::noEntry && file.find(documentStream, dual) != cfb::noEntry) {
            base = dual;
            result.statistics.dualStorage = true;
        }
        const auto entry = file.find(documentStream, base);
        if (entry == cfb::noEntry || file.entries()[entry].kind != cfb::EntryKind::stream)
            return fail(file.contains("PP40") ? Error::unsupported_version : Error::not_presentation);
        const auto stream = file.read(entry);
        if (!stream) return fail(ContainerError(stream.error));
        const Bytes data(stream.bytes);
        // PowerPoint 95 streams open with a 16-bit record type 3 and a segment length of 65535.
        if (data.size() >= 8 && U32(data, 0) == 3 && U32(data, 4) == 0xffff) return fail(Error::unsupported_version);
        std::optional<std::vector<std::byte>> currentUser;
        if (const auto user = file.find("Current User", base); user != cfb::noEntry && file.entries()[user].size <= 1024 * 1024)
            if (auto read = file.read(user)) currentUser = std::move(read.bytes);
        Reader(data, options, limits, result).run(currentUser);
        return result;
    } catch (const Abort& abort) {
        return fail(abort.error);
    } catch (...) { // std::bad_alloc, std::length_error
        return fail(Error::allocation_failed);
    }
}

bool Sniff(Bytes source) noexcept {
    if (!cfb::HasSignature(source)) return false;
    const auto opened = cfb::Open(source);
    return opened && (opened.file.contains(documentStream) || opened.file.contains("PP40"));
}

std::string_view ErrorCode(Error error) noexcept {
    switch (error) {
        case Error::none: return "none";
        case Error::source_limit: return "source_limit";
        case Error::not_compound_file: return "not_compound_file";
        case Error::open_xml_package: return "open_xml_package";
        case Error::truncated: return "truncated";
        case Error::invalid_container: return "invalid_container";
        case Error::not_presentation: return "not_presentation";
        case Error::unsupported_version: return "unsupported_version";
        case Error::encrypted: return "encrypted";
        case Error::corrupt_edit_chain: return "corrupt_edit_chain";
        case Error::corrupt_document: return "corrupt_document";
        case Error::corrupt_record: return "corrupt_record";
        case Error::missing_slide: return "missing_slide";
        case Error::no_slides: return "no_slides";
        case Error::nesting_limit: return "nesting_limit";
        case Error::record_limit: return "record_limit";
        case Error::slide_limit: return "slide_limit";
        case Error::block_limit: return "block_limit";
        case Error::model_limit: return "model_limit";
        case Error::allocation_failed: return "allocation_failed";
    }
    return "unknown";
}
std::string_view ErrorMessage(Error error) noexcept {
    switch (error) {
        case Error::none: return "Presentation extracted.";
        case Error::source_limit: return "The presentation is larger than this conversion admits.";
        case Error::not_compound_file: return "The file is not a PowerPoint 97-2003 presentation.";
        case Error::open_xml_package: return "The file is a ZIP package (probably PPTX), not a PowerPoint 97-2003 presentation.";
        case Error::truncated: return "The presentation file is truncated.";
        case Error::invalid_container: return "The compound file that holds the presentation is damaged or too large.";
        case Error::not_presentation: return "The compound file holds no PowerPoint document.";
        case Error::unsupported_version: return "Presentations from PowerPoint 95 or earlier are not supported.";
        case Error::encrypted: return "The presentation is encrypted; save a copy without a password.";
        case Error::corrupt_edit_chain: return "The presentation's save history is damaged.";
        case Error::corrupt_document: return "The presentation's document or slide list is damaged.";
        case Error::corrupt_record: return "A record in the presentation runs past the record that contains it.";
        case Error::missing_slide: return "A slide or notes page listed by the presentation is missing.";
        case Error::no_slides: return "The presentation has no slides.";
        case Error::nesting_limit: return "Shape groups are nested deeper than this conversion admits.";
        case Error::record_limit: return "The presentation holds more records than this conversion admits.";
        case Error::slide_limit: return "The presentation has more slides than this conversion admits.";
        case Error::block_limit: return "The presentation has more paragraphs than this conversion admits.";
        case Error::model_limit: return "The presentation needs more memory than this conversion admits.";
        case Error::allocation_failed: return "The conversion ran out of memory.";
    }
    return "PowerPoint conversion failed.";
}
} // namespace arken::fmt::ppt
