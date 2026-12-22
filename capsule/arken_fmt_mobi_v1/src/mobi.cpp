#include "detail.hpp"
#include <new>

namespace arken::fmt::mobi {
namespace {
using namespace detail;
constexpr std::string_view boundaryMark = "BOUNDARY";

// The record of the KF8 header inside a joint MOBI 6 + KF8 file, or 0. EXTH 121 names it;
// the record before it is always the boundary mark, which is also searched for directly.
std::size_t JointKf8(const Database& db, const Header& first) {
    const auto usable = [&](std::size_t at) {
        return at >= 2 && at < db.records.size() && db.records[at - 1].substr(0, 8) == boundaryMark
            && db.records[at].size() >= 40 && db.records[at].substr(16, 4) == "MOBI" && Be32(db.records[at], 36, Error::invalid_header) == 8;
    };
    for (const auto& [type, value] : first.exth.entries)
        if (type == 121 && value.size() == 4)
            if (const std::size_t at = Be32(value, 0, Error::invalid_header); usable(at)) return at;
    for (std::size_t i = first.textRecords + 1; i + 1 < db.records.size(); ++i)
        if (db.records[i].size() == 8 && usable(i + 1)) return i + 1;
    return 0;
}

// Report values are short single-line text.
std::string Short(std::string text) {
    constexpr std::size_t maximum = 256;
    if (text.size() <= maximum) return text;
    std::size_t cut = maximum;
    while (cut > 0 && (static_cast<unsigned char>(text[cut]) & 0xc0) == 0x80) --cut;
    return text.substr(0, cut) + "...";
}

DecodeResult Run(std::string_view source, const Limits& limits) {
    DecodeResult result;
    auto& report = result.report;
    const auto count = [&](std::string name, std::uint64_t value) {
        if (value) report.emplace_back(std::move(name), std::to_string(value));
    };
    const auto db = ReadDatabase(source);
    auto header = ReadHeader(db, 0);
    const auto first = header;
    bool joint = false;
    if (header.mobi && header.version != 8)
        if (const auto at = JointKf8(db, header)) {
            header = ReadHeader(db, at);
            joint = true;
        }
    const bool kf8 = header.version == 8 && header.mobi;
    const auto text = ReadText(db, header, limits);
    if (text.substr(0, 4) == "%MOP") Fail(Error::unsupported_replica);

    CharacterCounts characters, ignored;
    const auto clean = [&](std::string_view raw, std::uint32_t codepage) {
        return CollapseSpace(DecodeReferences(ToUtf8(raw, codepage, ignored)));
    };
    const auto metadata = [&](std::uint32_t type) {
        std::vector<std::string> values;
        for (const Header* h : {static_cast<const Header*>(&header), &first}) {
            for (const auto& [id, raw] : h->exth.entries)
                if (id == type && values.size() < 32)
                    if (auto value = clean(raw, h->codepage); !value.empty()) values.push_back(std::move(value));
            if (!values.empty()) break;
        }
        return values;
    };
    std::string title;
    if (const auto updated = metadata(503); !updated.empty()) title = updated.front();
    if (title.empty()) title = clean(header.fullName, header.codepage);
    if (title.empty()) title = clean(first.fullName, first.codepage);
    if (title.empty()) title = clean(db.name, first.codepage);
    if (title.size() > 4096) title = Short(std::move(title));

    report.emplace_back("variant", kf8 ? "kf8" : header.mobi ? "mobi6" : "palmdoc");
    if (joint) report.emplace_back("joint_file_mobi6_part_skipped", "true");
    if (header.mobi) report.emplace_back("mobi_version", std::to_string(header.version));
    report.emplace_back("compression", header.compression == Compression::stored ? "none" : header.compression == Compression::lz77 ? "palmdoc" : "huff_cdic");
    report.emplace_back("encoding", header.codepage == 65001 ? "utf-8" : "cp1252");
    report.emplace_back("text_records", std::to_string(header.textRecords));
    report.emplace_back("text_bytes", std::to_string(text.size()));
    if (header.mobi && db.records.back().substr(0, 4) != "\xe9\x8e\r\n") report.emplace_back("end_record_missing", "true");
    count("text_bytes_beyond_declared", text.size() - header.textLength);
    if (!title.empty()) report.emplace_back("title", Short(title));
    for (const auto& [type, name] : {std::pair<std::uint32_t, const char*>{100, "author"}, {101, "publisher"}, {106, "date"}, {104, "isbn"}, {524, "language"}})
        for (auto& value : metadata(type)) report.emplace_back(name, Short(std::move(value)));

    ModelWriter writer(result.document, limits);
    if (kf8) {
        const auto book = ReassembleKf8(db, header, text, limits);
        report.emplace_back("kf8_reassembled", book.reassembled ? "true" : "false");
        report.emplace_back("kf8_parts", std::to_string(book.parts.size()));
        report.emplace_back("kf8_fragments", std::to_string(book.fragments));
        count("kf8_fragments_relocated", book.relocated);
        count("kf8_unreferenced_bytes", book.unreferencedBytes);
        count("kf8_other_flows_dropped", book.otherFlows);
        for (const auto& part : book.parts) writer.Markup(ToUtf8(part, header.codepage, characters));
    } else {
        const auto utf8 = ToUtf8(text, header.codepage, characters);
        bool markup = header.mobi;
        if (!markup) { // A .prc without a MOBI header holds either plain text or early Mobipocket markup.
            std::string head = utf8.substr(0, 4096);
            for (auto& c : head) c = Lower(c);
            for (const std::string_view tag : {"<html", "<body", "<head>", "<p>", "<p ", "<br>", "<div"}) markup = markup || head.find(tag) != std::string::npos;
        }
        if (markup) writer.Markup(utf8);
        else writer.Plain(utf8);
        writer.FlattenLayoutQuotations();
        report.emplace_back("markup", markup ? "true" : "false");
    }
    if (!writer.HasContent()) Fail(Error::no_text);
    writer.Title(title);

    // Resource records of the part that was read (a joint file shares them with the other part).
    std::uint64_t images = 0, fonts = 0, media = 0;
    for (const auto record : db.records) {
        const auto starts = [&](std::string_view magic) { return record.substr(0, magic.size()) == magic; };
        if (starts("\xff\xd8\xff") || starts("GIF8") || starts("\x89PNG") || (starts("BM") && record.size() > 26 && record.substr(6, 4) == std::string_view("\0\0\0\0", 4))) ++images;
        else if (starts("FONT")) ++fonts;
        else if (starts("VIDE") || starts("AUDI")) ++media;
    }
    const auto& counts = writer.Counts();
    report.emplace_back("images_dropped", std::to_string(counts.images));
    report.emplace_back("image_records_dropped", std::to_string(images));
    count("font_records_dropped", fonts);
    count("media_records_dropped", media);
    count("internal_links_dropped", counts.internalLinks);
    count("other_links_dropped", counts.otherLinks);
    count("scripts_and_styles_dropped", counts.scripts);
    count("vector_graphics_dropped", counts.vector);
    count("formulas_dropped", counts.math);
    count("media_elements_dropped", counts.media);
    count("form_controls_dropped", counts.formControls);
    count("page_breaks", counts.pageBreaks);
    count("rules", counts.rules);
    if (first.orthographic != none32 && first.mobi) report.emplace_back("dictionary_index_dropped", "true");
    count("dictionary_entries", counts.dictionaryEntries);
    count("headings_from_font_size", counts.fontHeadings);
    count("layout_quotations_flattened", counts.layoutQuotations);
    count("nested_tables_flattened", counts.nestedTables);
    count("merged_cells_flattened", counts.spannedCells);
    count("unknown_entities_kept", counts.unknownEntities);
    count("malformed_tags", counts.malformedTags);
    count("invalid_characters_replaced", characters.replaced);
    count("control_characters_dropped", characters.controls);
    return result;
}

bool FirstRecordIsKf8(std::string_view s) {
    if (s.size() < 86) return false;
    const std::size_t at = Be32(s, 78, Error::truncated);
    return at <= s.size() && s.size() - at >= 40 && s.substr(at + 16, 4) == "MOBI" && Be32(s, at + 36, Error::truncated) == 8;
}
std::string_view View(std::span<const std::byte> bytes) { return {reinterpret_cast<const char*>(bytes.data()), bytes.size()}; }
}

DecodeResult Decode(std::span<const std::byte> source, const Limits& limits) noexcept {
    const auto fail = [](Error error) { DecodeResult r; r.error = error; return r; };
    if (source.size() > limits.maximumSourceBytes) return fail(Error::source_limit);
    try {
        return Run(View(source), limits);
    } catch (const Failure& failure) {
        return fail(failure.error);
    } catch (const std::exception&) { // bad_alloc or length_error.
        return fail(Error::allocation_failed);
    }
}
bool LooksLikeMobi(std::span<const std::byte> bytes) noexcept {
    const auto s = View(bytes);
    return s.size() >= 78 && (s.substr(60, 8) == "BOOKMOBI" || EqualsNoCase(s.substr(60, 8), "TEXtREAd"));
}
bool LooksLikeKf8(std::span<const std::byte> bytes) noexcept {
    return LooksLikeMobi(bytes) && FirstRecordIsKf8(View(bytes));
}

std::string_view ErrorCode(Error error) noexcept {
    switch (error) {
        case Error::none: return "none"; case Error::source_limit: return "source_limit";
        case Error::truncated: return "truncated"; case Error::wrong_magic: return "wrong_magic";
        case Error::unsupported_topaz: case Error::unsupported_kfx: case Error::unsupported_ereader:
        case Error::unsupported_replica: return "unsupported_variant";
        case Error::invalid_container: return "invalid_container"; case Error::invalid_header: return "invalid_header";
        case Error::drm: return "drm"; case Error::unsupported_compression: return "unsupported_compression";
        case Error::unsupported_encoding: return "unsupported_encoding"; case Error::corrupt_text: return "corrupt_text";
        case Error::invalid_index: return "invalid_index"; case Error::text_limit: return "text_limit";
        case Error::item_limit: return "item_limit"; case Error::nesting_limit: return "nesting_limit";
        case Error::no_text: return "no_text"; case Error::allocation_failed: return "allocation_failed";
    }
    return "unknown";
}
std::string_view ErrorMessage(Error error) noexcept {
    switch (error) {
        case Error::none: return "E-book text extracted.";
        case Error::source_limit: return "The e-book is larger than this conversion admits.";
        case Error::truncated: return "The e-book file is truncated.";
        case Error::wrong_magic: return "The file is not a Mobipocket or Kindle e-book.";
        case Error::unsupported_topaz: return "Topaz e-books (.azw1, .tpz) are not supported.";
        case Error::unsupported_kfx: return "KFX e-books are not supported; use the AZW3 or MOBI form.";
        case Error::unsupported_ereader: return "This Palm e-book is of another type (eReader, Plucker, zTXT, ...), not Mobipocket.";
        case Error::unsupported_replica: return "Print Replica books hold a PDF, not book text, and are not supported.";
        case Error::invalid_container: return "The e-book's record table is inconsistent.";
        case Error::invalid_header: return "The e-book's header is inconsistent.";
        case Error::drm: return "The e-book is protected by DRM and cannot be converted.";
        case Error::unsupported_compression: return "The e-book uses an unknown text compression.";
        case Error::unsupported_encoding: return "Only CP1252 and UTF-8 e-books are supported.";
        case Error::corrupt_text: return "The e-book's compressed text is damaged.";
        case Error::invalid_index: return "The KF8 index tables are damaged.";
        case Error::text_limit: return "The e-book's text is larger than this conversion admits.";
        case Error::item_limit: return "The e-book has more blocks or table cells than this conversion admits.";
        case Error::nesting_limit: return "The e-book's markup is nested too deeply.";
        case Error::no_text: return "The e-book holds no text (for example only images).";
        case Error::allocation_failed: return "The conversion ran out of memory.";
    }
    return "E-book conversion failed.";
}
} // namespace arken::fmt::mobi
