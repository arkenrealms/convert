#include "arken_fmt_cfb_v1/cfb.hpp"
#include "detail.hpp"
#include <algorithm>
#include <new>
#include <optional>

namespace arken::fmt::hwp {
namespace {
using namespace detail;

// Record tags ("Hangul Document File Format 5.0", HWPTAG_BEGIN = 0x010).
enum Tag : std::uint32_t {
    tagDocumentProperties = 0x10, tagCharShape = 0x15, tagParaShape = 0x19, tagStyle = 0x1a, tagTrackChange = 0x60,
    tagParaHeader = 0x42, tagParaText = 0x43, tagParaCharShape = 0x44, tagParaLineSeg = 0x45, tagParaRangeTag = 0x46,
    tagCtrlHeader = 0x47, tagListHeader = 0x48, tagShapeComponent = 0x4c, tagTable = 0x4d, tagShapeLine = 0x4e,
    tagShapeCurve = 0x53, tagShapeOle = 0x54, tagShapePicture = 0x55, tagCtrlData = 0x57, tagEquation = 0x58,
    tagTextArt = 0x5a, tagMemoList = 0x5d, tagChart = 0x5f, tagVideo = 0x62
};
constexpr std::uint32_t Id(const char (&s)[5]) {
    return (std::uint32_t(static_cast<unsigned char>(s[0])) << 24) | (std::uint32_t(static_cast<unsigned char>(s[1])) << 16) |
           (std::uint32_t(static_cast<unsigned char>(s[2])) << 8) | std::uint32_t(static_cast<unsigned char>(s[3]));
}

struct Record {
    std::uint32_t tag = 0, level = 0;
    std::size_t offset = 0, size = 0;
};
class Records {
public:
    Records(Bytes bytes, std::uint64_t& remaining) : bytes_(bytes) {
        for (std::size_t at = 0; at < bytes.size();) {
            if (bytes.size() - at < 4) Fail(Error::corrupt_record, "A record header is truncated.");
            const auto header = U32(bytes, at);
            at += 4;
            std::size_t size = header >> 20;
            if (size == 0xfff) {
                if (bytes.size() - at < 4) Fail(Error::corrupt_record, "A record header is truncated.");
                size = U32(bytes, at);
                at += 4;
            }
            if (size > bytes.size() - at) Fail(Error::corrupt_record, "A record is longer than its stream.");
            if (!remaining) Fail(Error::record_limit);
            --remaining;
            records_.push_back({header & 0x3ff, (header >> 10) & 0x3ff, at, size});
            at += size;
        }
    }
    [[nodiscard]] std::size_t size() const noexcept { return records_.size(); }
    [[nodiscard]] const Record& operator[](std::size_t i) const { return records_[i]; }
    [[nodiscard]] Bytes data(std::size_t i) const { return bytes_.subspan(records_[i].offset, records_[i].size); }
    // First record after `i` that is not nested inside it.
    [[nodiscard]] std::size_t after(std::size_t i, std::size_t end) const {
        auto j = i + 1;
        while (j < end && records_[j].level > records_[i].level) ++j;
        return j;
    }

private:
    Bytes bytes_;
    std::vector<Record> records_;
};

// WORD length + UTF-16LE text, the string form used throughout the format.
Bytes CountedText(Bytes data, std::size_t& at, Error error) {
    if (at > data.size() || data.size() - at < 2) Fail(error);
    const std::size_t bytes = std::size_t(U16(data, at)) * 2;
    at += 2;
    if (bytes > data.size() - at) Fail(error);
    const auto text = data.subspan(at, bytes);
    at += bytes;
    return text;
}

struct DocumentInfo {
    std::uint32_t sections = 0;
    std::vector<std::uint8_t> characterShapes; // bit 0 italic, bit 1 bold
    std::vector<ParagraphKind> paragraphShapes;
    std::vector<std::uint32_t> outlineStyles; // OutlineStyleLevel per style
    bool trackedChanges = false;
};
DocumentInfo ReadDocumentInfo(Bytes bytes, Statistics& stats, std::uint64_t& remaining) {
    DocumentInfo info;
    const Records records(bytes, remaining);
    for (std::size_t i = 0; i < records.size(); ++i) {
        const auto data = records.data(i);
        switch (records[i].tag) {
        case tagDocumentProperties:
            if (data.size() < 2) Fail(Error::corrupt_record);
            info.sections = U16(data, 0);
            break;
        case tagCharShape:
            if (data.size() < 50) Fail(Error::corrupt_record, "A character shape is truncated.");
            info.characterShapes.push_back(static_cast<std::uint8_t>(U32(data, 46) & 3));
            break;
        case tagParaShape: {
            if (data.size() < 4) Fail(Error::corrupt_record, "A paragraph shape is truncated.");
            const auto attributes = U32(data, 0);
            info.paragraphShapes.push_back({static_cast<Head>((attributes >> 23) & 3), (attributes >> 25) & 7});
            break;
        }
        case tagStyle: {
            std::size_t at = 0;
            Statistics ignored; // style names are not part of the output
            auto level = OutlineStyleLevel(DecodeUtf16(CountedText(data, at, Error::corrupt_record), ignored));
            if (!level) level = OutlineStyleLevel(DecodeUtf16(CountedText(data, at, Error::corrupt_record), ignored));
            info.outlineStyles.push_back(level);
            break;
        }
        case tagTrackChange:
            info.trackedChanges = true;
            break;
        default:
            break;
        }
    }
    (void)stats;
    if (!info.sections) Fail(Error::corrupt_record, "The document information names no section.");
    return info;
}

class Section {
public:
    Section(const Records& records, const DocumentInfo& info, Context& context) : records_(records), info_(info), context_(context) {}
    void run(Blocks& sink) {
        if (!records_.size()) Fail(Error::corrupt_record, "A section is empty.");
        for (std::size_t i = 0; i < records_.size();) {
            if (records_[i].tag != tagParaHeader || records_[i].level != 0) Fail(Error::corrupt_record, "A section holds records outside its paragraphs.");
            const auto next = records_.after(i, records_.size());
            paragraph(i, next, sink);
            i = next;
        }
    }

private:
    struct Shape {
        std::uint32_t position, id;
    };
    [[nodiscard]] ParagraphKind kind(Bytes header) const {
        const auto shape = U16(header, 8), style = U8(header, 10);
        ParagraphKind result;
        if (shape < info_.paragraphShapes.size()) result = info_.paragraphShapes[shape];
        else ++context_.stats.unresolvedStyles;
        if (result.head == Head::none && style < info_.outlineStyles.size() && info_.outlineStyles[style])
            result = {Head::outline, info_.outlineStyles[style] - 1};
        return result;
    }

    void paragraph(std::size_t at, std::size_t end, Blocks& sink) {
        const auto header = records_.data(at);
        if (header.size() < 12) Fail(Error::corrupt_record, "A paragraph header is truncated.");
        const auto level = records_[at].level + 1;
        std::optional<Bytes> text;
        std::vector<Shape> shapes;
        std::vector<std::size_t> controls;
        bool memo = false, list = false;
        for (auto i = at + 1; i < end; i = records_.after(i, end)) {
            if (records_[i].level != level) Fail(Error::corrupt_record, "Record levels are inconsistent.");
            const auto data = records_.data(i);
            const auto tag = records_[i].tag;
            if (tag == tagParaText) {
                if (text || data.size() % 2) Fail(Error::corrupt_text);
                text = data;
            } else if (tag == tagParaCharShape) {
                if (data.size() % 8) Fail(Error::corrupt_record);
                for (std::size_t k = 0; k < data.size(); k += 8) shapes.push_back({U32(data, k), U32(data, k + 4)});
            } else if (tag == tagCtrlHeader) {
                if (data.size() < 4) Fail(Error::corrupt_record, "A control header is truncated.");
                controls.push_back(i);
            } else if (tag == tagMemoList) {
                ++context_.stats.memosDropped; // its list and paragraphs follow at this level
                memo = list = true;
            } else if (tag == tagListHeader) { // otherwise a list here is a master page of the last page
                if (!memo) ++context_.stats.masterPagesDropped;
                memo = false;
                list = true;
            } else if (tag == tagParaHeader) {
                if (!list) Fail(Error::corrupt_record, "A nested paragraph belongs to no list.");
            } else if (tag != tagParaLineSeg && tag != tagParaRangeTag && tag != tagCtrlData) {
                ++context_.stats.unknownObjects;
            }
        }
        const auto length = U32(header, 0) & 0x7fffffffu;
        if (text ? text->size() / 2 != length : length > 1) Fail(Error::corrupt_text, "A paragraph's text length does not match its header.");

        Paragraph out(context_, sink, kind(header));
        std::size_t control = 0;
        if (text) characters(*text, shapes, controls, control, end, out);
        if (control != controls.size()) Fail(Error::corrupt_text, "A control has no place in the paragraph text.");
        out.end();
    }

    // Format in effect: bold, italic and link target.
    struct Format {
        bool bold = false, italic = false;
        Link link;
    };
    void characters(Bytes text, const std::vector<Shape>& shapes, const std::vector<std::size_t>& controls, std::size_t& control,
                    std::size_t end, Paragraph& out) {
        const auto units = text.size() / 2;
        Format format;
        std::vector<Link> fields; // per open field; others inherit the enclosing link
        std::size_t shape = 0;
        std::string pending;
        Utf16Decoder decoder(pending, context_.stats);
        const auto flush = [&] {
            decoder.flush();
            out.text(pending, format.bold, format.italic, format.link);
            pending.clear();
        };
        for (std::size_t i = 0; i < units;) {
            while (shape < shapes.size() && shapes[shape].position <= i) {
                const auto id = shapes[shape++].id;
                std::uint8_t bits = 0;
                if (id < info_.characterShapes.size()) bits = info_.characterShapes[id];
                else ++context_.stats.unresolvedStyles;
                const bool italic = bits & 1, bold = bits & 2;
                if (italic == format.italic && bold == format.bold) continue;
                flush();
                format.italic = italic;
                format.bold = bold;
            }
            const auto code = U16(text, i * 2);
            if (code >= 0x20) {
                decoder.unit(code);
                ++i;
                continue;
            }
            if (code == 0 || code == 10 || code == 13 || code >= 24) { // one unit
                ++i;
                switch (code) {
                case 10: decoder.unit('\n'); break;
                case 13:
                    if (i != units) Fail(Error::corrupt_text, "A paragraph continues after its end mark.");
                    break;
                case 24: decoder.unit('-'); break;
                case 30: decoder.unit(0xa0); break;
                case 31: decoder.unit(' '); break;
                default: ++context_.stats.reservedCharactersDropped; break;
                }
                continue;
            }
            // Eight units: the code, six units of payload, the code again.
            if (units - i < 8 || U16(text, (i + 7) * 2) != code) Fail(Error::corrupt_text, "A control sequence in the text is damaged.");
            const auto id = U32(text, (i + 1) * 2);
            i += 8;
            if (code == 9) {
                decoder.unit('\t');
                continue;
            }
            if (code == 4) { // field end
                flush();
                if (!fields.empty()) fields.pop_back();
                format.link = fields.empty() ? Link() : fields.back();
                continue;
            }
            if (code == 8) continue; // title mark
            if (code >= 5 && code <= 7) {
                ++context_.stats.reservedCharactersDropped;
                continue;
            }
            if (code == 19 || code == 20) {
                ++context_.stats.reservedCharactersDropped;
                continue;
            }
            // Extended control: described by the next control header of the paragraph.
            if (control >= controls.size()) Fail(Error::corrupt_text, "A control in the text has no definition.");
            const auto record = controls[control++];
            const auto header = records_.data(record);
            const auto defined = U32(header, 0);
            // Fields may be named by a more specific id in the text ("%%*c") than in the definition ("%unk").
            const bool matches = code == 3 ? (id >> 24) == '%' && (defined >> 24) == '%' : defined == id;
            if (!matches) Fail(Error::corrupt_text, "A control does not match its definition.");
            flush();
            if (code == 3) {
                fields.push_back(defined == Id("%hlk") ? hyperlink(header) : fields.empty() ? Link() : fields.back());
                format.link = fields.back();
                continue;
            }
            object(id, record, records_.after(record, end), out, format);
        }
        flush();
    }

    Link hyperlink(Bytes header) {
        std::size_t at = 9; // id, attributes, one more attribute byte
        auto target = LinkTarget(DecodeUtf16(CountedText(header, at, Error::corrupt_record), context_.stats));
        if (!target.empty()) ++context_.stats.links;
        return MakeLink(std::move(target));
    }

    void object(std::uint32_t id, std::size_t at, std::size_t end, Paragraph& out, const Format& format) {
        auto& stats = context_.stats;
        switch (id) {
        case Id("tbl "): table(at, end, out); break;
        case Id("gso "): shapes(at, end, out); break;
        case Id("eqed"): equation(at, end, out, format); break;
        case Id("fn  "): ++stats.footnotesDropped; break;
        case Id("en  "): ++stats.endnotesDropped; break;
        case Id("head"): ++stats.headersDropped; break;
        case Id("foot"): ++stats.footersDropped; break;
        case Id("tcmt"): ++stats.hiddenCommentsDropped; break;
        case Id("form"): ++stats.formControlsDropped; break;
        case Id("atno"): number(records_.data(at), out, format); break;
        case Id("tdut"): { // main text with an annotation above or below it
            const auto header = records_.data(at);
            std::size_t offset = 4;
            const auto base = DecodeUtf16(CountedText(header, offset, Error::corrupt_record), stats);
            const auto note = DecodeUtf16(CountedText(header, offset, Error::corrupt_record), stats);
            out.text(note.empty() ? base : base + "(" + note + ")", format.bold, format.italic, format.link);
            break;
        }
        case Id("tcps"): { // overlapping characters
            const auto header = records_.data(at);
            if (header.size() == 4) break;
            std::size_t offset = 4;
            out.text(DecodeUtf16(CountedText(header, offset, Error::corrupt_record), stats), format.bold, format.italic, format.link);
            break;
        }
        case Id("secd"):
            ++stats.layoutControlsDropped;
            for (auto i = at + 1; i < end; i = records_.after(i, end))
                if (records_[i].tag == tagListHeader) ++stats.masterPagesDropped;
            break;
        case Id("cold"): case Id("nwno"): case Id("pghd"): case Id("pgct"): case Id("pgnp"): case Id("idxm"): case Id("bokm"):
            ++stats.layoutControlsDropped;
            break;
        default:
            ++stats.unknownObjects;
            break;
        }
    }

    void number(Bytes header, Paragraph& out, const Format& format) {
        if (header.size() < 16) Fail(Error::corrupt_record, "An automatic number is truncated.");
        const auto attributes = U32(header, 4);
        if ((attributes & 0xf) == 0) {
            ++context_.stats.pageNumbersDropped;
            return;
        }
        const auto decoration = [&](std::size_t at) {
            return U16(header, at) ? DecodeUtf16(header.subspan(at, 2), context_.stats) : std::string();
        };
        AddAutomaticNumber(out, context_.stats, U16(header, 8), decoration(12), decoration(14), ((attributes >> 4) & 0xff) == 0,
                           format.bold, format.italic, format.link);
    }

    void equation(std::size_t at, std::size_t end, Paragraph& out, const Format& format) {
        bool found = false;
        for (auto i = at + 1; i < end; i = records_.after(i, end)) { // not the equations inside its caption
            if (records_[i].tag != tagEquation) continue;
            std::size_t offset = 4;
            out.text(DecodeUtf16(CountedText(records_.data(i), offset, Error::corrupt_record), context_.stats), format.bold, format.italic, format.link);
            found = true;
        }
        if (found) ++context_.stats.equationsAsScript;
        else ++context_.stats.unknownObjects;
        shapes(at, end, out);
    }

    // Every paragraph inside a drawing object (text boxes, groups of them, captions) follows the
    // anchoring paragraph; the graphics are counted.
    void shapes(std::size_t at, std::size_t end, Paragraph& out) {
        const Nesting nesting(context_);
        auto& stats = context_.stats;
        for (auto i = at + 1; i < end;) {
            const auto tag = records_[i].tag;
            if (tag == tagParaHeader) {
                const auto next = records_.after(i, end);
                paragraph(i, next, out.following());
                i = next;
                continue;
            }
            if (tag == tagListHeader) {
                if (records_[i].level == records_[at].level + 1) ++stats.captions;
                else ++stats.textBoxes;
            } else if (tag >= tagShapeLine && tag <= tagShapeCurve) {
                ++stats.drawingsDropped;
            } else if (tag == tagShapeOle) {
                ++stats.oleObjectsDropped;
            } else if (tag == tagShapePicture) {
                ++stats.picturesDropped;
            } else if (tag == tagVideo) {
                ++stats.videosDropped;
            } else if (tag == tagChart) {
                ++stats.chartsDropped;
            } else if (tag == tagTextArt) {
                ++stats.drawingsDropped;
                std::size_t offset = 32; // four corner points
                Paragraph art(context_, out.following(), {});
                art.text(DecodeUtf16(CountedText(records_.data(i), offset, Error::corrupt_record), stats), false, false, {});
                art.end();
            }
            ++i;
        }
    }

    void table(std::size_t at, std::size_t end, Paragraph& out) {
        const Nesting nesting(context_);
        const auto level = records_[at].level + 1;
        std::uint64_t rows = 0, columns = 0;
        bool defined = false, captionFirst = false;
        Blocks caption;
        std::vector<CellContent> cells;
        Blocks* sink = nullptr;
        for (auto i = at + 1; i < end;) {
            const auto next = records_.after(i, end);
            const auto data = records_.data(i);
            const auto tag = records_[i].tag;
            if (records_[i].level != level) Fail(Error::corrupt_record, "Record levels are inconsistent.");
            if (tag == tagTable) {
                if (defined || data.size() < 8) Fail(Error::corrupt_table);
                defined = true;
                rows = U16(data, 4);
                columns = U16(data, 6);
                sink = nullptr;
            } else if (tag == tagListHeader && !defined) {
                if (data.size() >= 12) captionFirst = (U32(data, 8) & 3) == 2 || (U32(data, 8) & 3) == 0; // left, top
                sink = &caption;
            } else if (tag == tagListHeader) {
                if (data.size() < 16) Fail(Error::corrupt_table, "A table cell header is truncated.");
                context_.budget.item(1);
                context_.budget.memory(sizeof(CellContent));
                auto& cell = cells.emplace_back();
                cell.column = U16(data, 8);
                cell.row = U16(data, 10);
                cell.columnSpan = U16(data, 12);
                cell.rowSpan = U16(data, 14);
                sink = &cell.blocks;
            } else if (tag == tagParaHeader) {
                if (!sink) Fail(Error::corrupt_table, "A table paragraph lies outside its cells.");
                paragraph(i, next, *sink);
            }
            i = next;
        }
        if (!defined) Fail(Error::corrupt_table, "A table has no definition.");
        out.table(rows, columns, std::move(cells), std::move(caption), captionFirst);
    }

    const Records& records_;
    const DocumentInfo& info_;
    Context& context_;
};

class Reader {
public:
    Reader(const cfb::File& file, const Limits& limits) : file_(file), expandable_(limits.maximumExpandedBytes), unread_(2 * file.sourceBytes()) {}
    void compressed(bool value) { compressed_ = value; }
    std::vector<std::byte> stream(std::string_view path) {
        auto raw = this->raw(path);
        if (!compressed_) {
            if (raw.size() > expandable_) Fail(Error::expansion_limit);
            expandable_ -= raw.size();
            return raw;
        }
        auto inflated = InflateRaw(raw, expandable_, 0);
        expandable_ -= inflated.bytes.size();
        // Hangul appends CRC-32 (zero when not computed) and the expanded size; other writers omit both.
        const auto trailer = Bytes(raw).subspan(inflated.consumed);
        if (trailer.size() != 0 && trailer.size() != 8) Fail(Error::corrupt_stream, "Unexpected data follows a compressed stream.");
        if (trailer.size() == 8) {
            if (U32(trailer, 4) != inflated.bytes.size()) Fail(Error::corrupt_stream, "A compressed stream does not have its declared size.");
            const auto crc = U32(trailer, 0);
            if (crc && crc != Crc32(inflated.bytes)) Fail(Error::corrupt_stream, "A compressed stream does not match its checksum.");
        }
        return std::move(inflated.bytes);
    }
    std::vector<std::byte> raw(std::string_view path) {
        auto read = file_.read(path);
        if (read.error == cfb::Error::allocation_failed) Fail(Error::allocation_failed);
        if (read.error == cfb::Error::not_found || read.error == cfb::Error::not_a_stream) Fail(Error::missing_stream);
        if (read.error == cfb::Error::stream_limit) Fail(Error::source_limit);
        if (!read) Fail(Error::invalid_container, cfb::ErrorMessage(read.error));
        if (read.bytes.size() > unread_) Fail(Error::invalid_container, "Streams of the compound file overlap.");
        unread_ -= read.bytes.size();
        return std::move(read.bytes);
    }

private:
    const cfb::File& file_;
    std::uint64_t expandable_;
    std::uint64_t unread_; // stored bytes still admitted: distinct streams do not share sectors
    bool compressed_ = false;
};

constexpr std::string_view signature = "HWP Document File";
bool HasText(Bytes bytes, std::string_view text) {
    if (bytes.size() < text.size()) return false;
    for (std::size_t i = 0; i < text.size(); ++i)
        if (U8(bytes, i) != static_cast<unsigned char>(text[i])) return false;
    return true;
}

void ReadBody(Reader& reader, const cfb::File& file, const Limits& limits, Result& result) {
    std::uint64_t remaining = limits.maximumRecords;
    Context context{limits, result.statistics, {limits.maximumItems, limits.maximumModelBytes}, 0};
    const auto information = reader.stream("DocInfo");
    const auto info = ReadDocumentInfo(information, result.statistics, remaining);
    result.trackedChanges = result.trackedChanges || info.trackedChanges;
    for (std::uint32_t i = 0; i < info.sections; ++i) {
        const auto body = reader.stream("BodyText/Section" + std::to_string(i));
        const Records records(body, remaining);
        Section(records, info, context).run(result.document.blocks);
        ++result.statistics.sections;
    }
    if (file.contains("BodyText/Section" + std::to_string(info.sections))) ++result.statistics.unlistedSections;
}
void ReadPreview(Reader& reader, const Limits& limits, Result& result) {
    Context context{limits, result.statistics, {limits.maximumItems, limits.maximumModelBytes}, 0};
    const auto text = DecodeUtf16(reader.raw("PrvText"), result.statistics);
    for (std::size_t at = 0; at < text.size();) {
        const auto end = std::min(text.find('\n', at), text.size());
        Paragraph paragraph(context, result.document.blocks, {});
        paragraph.text(std::string_view(text).substr(at, end - at), false, false, {});
        paragraph.end();
        at = end + 1;
    }
}
}

bool LooksLikeHwp(Bytes bytes) noexcept {
    if (HasText(bytes, signature)) return true; // HWP 3.x and earlier: recognized to be rejected by name
    if (!cfb::HasSignature(bytes)) return false;
    const auto opened = cfb::Open(bytes);
    if (!opened) return false;
    const auto header = opened.file.read("FileHeader");
    return header && header.bytes.size() <= 4096 && HasText(header.bytes, signature);
}

Result DecodeHwp(Bytes source, const Limits& limits, const Options& options) noexcept {
    Result result;
    const auto fail = [](Error error, std::string_view detail) {
        Result failed;
        failed.error = error;
        failed.detail = detail;
        return failed;
    };
    try {
        if (source.size() > limits.maximumSourceBytes) return fail(Error::source_limit, {});
        if (HasText(source, signature)) return fail(Error::unsupported_version, {});
        if (!cfb::HasSignature(source)) return fail(Error::not_hwp, {});
        cfb::Limits container;
        container.maximumSourceBytes = limits.maximumSourceBytes;
        container.maximumStreamBytes = limits.maximumExpandedBytes;
        const auto opened = cfb::Open(source, container);
        if (opened.error == cfb::Error::allocation_failed) return fail(Error::allocation_failed, {});
        if (!opened) return fail(Error::invalid_container, cfb::ErrorMessage(opened.error));
        if (!opened.file.contains("FileHeader")) return fail(Error::not_hwp, {});

        Reader reader(opened.file, limits);
        const auto header = reader.raw("FileHeader");
        if (!HasText(header, signature)) return fail(Error::not_hwp, {});
        if (header.size() < 40) return fail(Error::corrupt_record, "The file header is truncated.");
        const auto version = U32(header, 32), flags = U32(header, 36);
        result.version = std::to_string(version >> 24) + "." + std::to_string((version >> 16) & 255) + "." +
                         std::to_string((version >> 8) & 255) + "." + std::to_string(version & 255);
        if (version >> 24 != 5) return fail(Error::unsupported_version, {});
        if (flags & 0x002) return fail(Error::password_protected, {});
        if (flags & 0x510) return fail(Error::drm_protected, {}); // DRM, certificate encryption, certificate DRM
        if (flags & 0x004) return fail(Error::distribution_document, {});
        result.compressed = flags & 1;
        result.trackedChanges = flags & 0x4000;
        reader.compressed(result.compressed);
        try {
            ReadBody(reader, opened.file, limits, result);
            return result;
        } catch (const Stop& stop) {
            const bool damaged = stop.error == Error::missing_stream || stop.error == Error::corrupt_stream || stop.error == Error::invalid_container ||
                stop.error == Error::corrupt_record || stop.error == Error::corrupt_text || stop.error == Error::corrupt_table;
            if (!options.previewFallback || !damaged || !opened.file.contains("PrvText")) return fail(stop.error, stop.detail);
            result.statistics = {};
            result.document.blocks.clear();
            result.fromPreview = true;
            result.bodyError = stop.error;
        }
        ReadPreview(reader, limits, result);
        if (result.document.blocks.empty()) return fail(result.bodyError, "The document is damaged and its preview holds no text.");
        return result;
    } catch (const Stop& stop) {
        return fail(stop.error, stop.detail);
    } catch (const std::bad_alloc&) {
        return fail(Error::allocation_failed, {});
    } catch (...) {
        return fail(Error::allocation_failed, {});
    }
}
} // namespace arken::fmt::hwp
