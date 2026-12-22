#include "stream.hpp"
#include <algorithm>
#include <array>
#include <set>

namespace arken::fmt::tnef {
namespace {
namespace models = arken::file_conversion::v1::models;
namespace document = arken::document::v1;
constexpr std::uint32_t signature = 0x223e9f78;
constexpr std::size_t maximumNameBytes = 200;

bool StartsWithSignature(Bytes bytes) { return bytes.size() >= 4 && Reader(bytes).u32() == signature; }
std::string_view Trimmed(std::string_view text) {
    while (!text.empty() && (text.back() == '\0' || text.back() == ' ')) text.remove_suffix(1);
    while (!text.empty() && text.front() == ' ') text.remove_prefix(1);
    return text;
}
// A one-line string: the text up to its terminator.
std::string Line(std::string text) {
    if (const auto end = text.find('\0'); end != std::string::npos) text.resize(end);
    return std::string(Trimmed(text));
}

// Decoded text of one message, whose 8-bit strings use its declared code page.
class Texts {
public:
    Texts(const Message& message, bool lossy, Counts& counts) : message_(message), lossy_(lossy), counts_(counts) {}
    [[nodiscard]] std::string narrow(Bytes bytes) const { return DecodeText(bytes, message_.codePage, lossy_, counts_); }
    // The Unicode form of a string property when present, else the 8-bit form.
    [[nodiscard]] std::optional<std::string> property(const PropertyList& list, std::uint16_t id) const {
        if (const auto* wide = list.find(id, type::unicode)) return DecodeUtf16(wide->value, lossy_, counts_);
        if (const auto* text = list.find(id, type::string8)) return narrow(text->value);
        return std::nullopt;
    }
    [[nodiscard]] std::string line(const PropertyList& list, std::uint16_t id) const {
        auto text = property(list, id);
        return text ? Line(std::move(*text)) : std::string();
    }
    [[nodiscard]] std::string line(const std::optional<Bytes>& attribute) const {
        return attribute ? Line(narrow(*attribute)) : std::string();
    }
    [[nodiscard]] std::string subject() const {
        const auto& list = message_.properties;
        if (auto text = line(list, property::subject); !text.empty()) return text;
        if (auto text = line(message_.subject); !text.empty()) return text;
        if (auto text = line(list, property::normalizedSubject); !text.empty()) {
            const auto prefix = line(list, property::subjectPrefix);
            return prefix.empty() ? text : prefix + " " + text;
        }
        return line(list, property::conversationTopic);
    }

private:
    const Message& message_;
    bool lossy_;
    Counts& counts_;
};

struct Bodies {
    std::optional<std::string> text;
    std::optional<std::string> html; // bytes as stored; UTF-8 when `htmlCodePage` is 65001
    std::uint32_t htmlCodePage = 65001;
    std::optional<std::string> rtf;
};
std::string WithoutTerminator(std::string text) {
    while (!text.empty() && text.back() == '\0') text.pop_back();
    return text;
}
Bodies ReadBodies(const Message& message, const Texts& texts, std::uint64_t maximumBytes) {
    Bodies bodies;
    const auto& list = message.properties;
    const auto keep = [](std::optional<std::string>& slot, std::string text) {
        if (text = WithoutTerminator(std::move(text)); !text.empty()) slot = std::move(text);
    };
    if (auto text = texts.property(list, property::body)) keep(bodies.text, std::move(*text));
    if (!bodies.text && message.body) keep(bodies.text, texts.narrow(*message.body));
    const auto page = list.integer(property::internetCodePage).value_or(message.codePage);
    if (const auto* bytes = list.find(property::bodyHtml, type::binary)) {
        if (page != 1200) {
            keep(bodies.html, std::string(AsText(bytes->value)));
        } else { // UTF-16LE: a zero byte alone is the upper half of a character
            auto text = AsText(bytes->value);
            while (text.size() >= 2 && text.size() % 2 == 0 && text.ends_with(std::string_view("\0\0", 2))) text.remove_suffix(2);
            if (!text.empty()) bodies.html = std::string(text);
        }
        bodies.htmlCodePage = page;
    } else if (auto text = texts.property(list, property::bodyHtml)) {
        keep(bodies.html, std::move(*text));
    }
    if (const auto* bytes = list.find(property::rtfCompressed, type::binary); bytes && !bytes->value.empty()) {
        auto rtf = DecompressRtf(bytes->value, maximumBytes);
        if (!rtf) throw Reject{std::move(*rtf.failure)};
        keep(bodies.rtf, std::move(rtf.value));
    }
    return bodies;
}

enum class Payload { file, message, oleObject };
struct Item {
    Payload payload = Payload::file;
    Bytes data;
    std::string name; // sanitised, not yet unique
    std::string mediaType;
    std::optional<std::int64_t> modified;
};

bool Unsafe(char32_t c) {
    return c < 0x20 || (c >= 0x7f && c < 0xa0) || c == '<' || c == '>' || c == ':' || c == '"' || c == '|' || c == '?'
        || c == '*' || c == '/' || c == '\\' || (c >= 0x200e && c <= 0x200f) || (c >= 0x2028 && c <= 0x202e)
        || (c >= 0x2066 && c <= 0x2069) || c == 0xfeff;
}
bool ReservedDevice(std::string_view name) {
    std::string stem;
    for (const char c : name.substr(0, std::min(name.find('.'), name.size()))) stem += c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c;
    if (stem == "CON" || stem == "PRN" || stem == "AUX" || stem == "NUL") return true;
    return stem.size() == 4 && (stem.starts_with("COM") || stem.starts_with("LPT")) && stem[3] >= '1' && stem[3] <= '9';
}
// Cuts to at most `limit` bytes on a character boundary.
std::string_view Shortened(std::string_view text, std::size_t limit) {
    if (text.size() <= limit) return text;
    while (limit > 0 && (static_cast<unsigned char>(text[limit]) & 0xc0) == 0x80) --limit;
    return text.substr(0, limit);
}
std::size_t ExtensionAt(std::string_view name) {
    const auto dot = name.rfind('.');
    return dot == std::string_view::npos || dot == 0 || name.size() - dot > 16 ? name.size() : dot;
}
// One safe path segment. A file name that carries a path keeps its last component; a title keeps
// everything with separators replaced.
std::string SafeName(std::string_view stored, bool title, Counts& counts) {
    auto name = Trimmed(stored);
    if (!title)
        if (const auto cut = name.find_last_of("/\\"); cut != std::string_view::npos) name = name.substr(cut + 1);
    std::string safe;
    for (std::size_t at = 0; at < name.size();) {
        char32_t c = 0;
        const auto length = Utf8Step(name, at, &c); // decoded text is always valid UTF-8
        if (!length || Unsafe(c)) safe += '_';
        else safe.append(name, at, length);
        at += length ? length : 1;
    }
    while (!safe.empty() && (safe.back() == '.' || safe.back() == ' ')) safe.pop_back();
    if (safe.size() > maximumNameBytes) {
        const auto dot = ExtensionAt(safe);
        const auto extension = safe.substr(dot);
        safe = std::string(Shortened(std::string_view(safe).substr(0, dot), maximumNameBytes - extension.size())) + extension;
    }
    if (ReservedDevice(safe)) safe.insert(0, "_");
    if (!safe.empty() && safe != stored) ++counts["names_changed"];
    return safe;
}
std::string_view ExtensionFor(std::string_view mediaType) {
    constexpr std::array<std::pair<std::string_view, std::string_view>, 12> known{{{"image/jpeg", ".jpg"}, {"image/png", ".png"},
        {"image/gif", ".gif"}, {"image/bmp", ".bmp"}, {"image/tiff", ".tif"}, {"application/pdf", ".pdf"}, {"text/plain", ".txt"},
        {"text/html", ".html"}, {"text/calendar", ".ics"}, {"message/rfc822", ".eml"}, {"application/zip", ".zip"}, {"audio/mpeg", ".mp3"}}};
    for (const auto& [name, extension] : known)
        if (name == mediaType) return extension;
    return ".bin";
}

std::optional<std::int64_t> Modified(const Attachment& attachment) {
    if (const auto* time = attachment.properties.find(property::lastModified, type::systime)) {
        const auto ticks = Reader(time->value).u64(); // 100 ns since 1601-01-01 UTC
        if (ticks && ticks <= 0x7fffffffffffffffull) return static_cast<std::int64_t>(ticks / 10'000'000) - 11'644'473'600;
    }
    if (!attachment.modified || attachment.modified->size() < 12) return std::nullopt;
    Reader in(*attachment.modified);
    const std::int64_t year = in.u16(), month = in.u16(), day = in.u16(), hour = in.u16(), minute = in.u16(), second = in.u16();
    if (year < 1601 || year > 9999 || month < 1 || month > 12 || day < 1 || day > 31 || hour > 23 || minute > 59 || second > 59) return std::nullopt;
    const auto y = month <= 2 ? year - 1 : year; // days since 1970-01-01 in the proleptic Gregorian calendar
    const auto era = y / 400, yearOfEra = y - era * 400;
    const auto dayOfYear = (153 * (month + (month > 2 ? -3 : 9)) + 2) / 5 + day - 1;
    const auto days = era * 146097 + yearOfEra * 365 + yearOfEra / 4 - yearOfEra / 100 + dayOfYear - 719468;
    return days * 86400 + hour * 3600 + minute * 60 + second;
}

// Selects the payload and name of every attachment; an attachment by reference has no payload here.
std::vector<Item> ReadItems(const Message& message, const Texts& texts, Counts& counts) {
    constexpr std::array<std::uint8_t, 15> tail{0, 0, 0, 0, 0, 0, 0, 0xc0, 0, 0, 0, 0, 0, 0, 0x46}; // OLE identifiers xx03 0200.. / 0000000x
    std::vector<Item> items;
    std::size_t number = 0;
    for (const auto& attachment : message.attachments) {
        ++number;
        const auto& list = attachment.properties;
        Item item;
        const auto method = list.integer(property::attachMethod).value_or(1);
        if (const auto* object = list.find(property::attachData, type::object)) {
            // The value starts with the identifier of the interface that the rest is a stream of.
            Reader in(object->value);
            const auto identifier = in.take(16);
            const auto first = std::to_integer<std::uint8_t>(identifier[0]);
            const bool storageLike = (first == 0x0b || first == 0x0c)
                && std::equal(tail.begin(), tail.end(), identifier.begin() + 1, [](std::uint8_t a, std::byte b) { return std::byte{a} == b; });
            const std::array<std::uint8_t, 16> messageIdentifier{7, 3, 2, 0, 0, 0, 0, 0, 0xc0, 0, 0, 0, 0, 0, 0, 0x46};
            if (std::equal(messageIdentifier.begin(), messageIdentifier.end(), identifier.begin(), [](std::uint8_t a, std::byte b) { return std::byte{a} == b; })) {
                item.payload = Payload::message;
                item.data = in.rest();
                if (!StartsWithSignature(item.data)) Fail("malformed_embedded_message", "An embedded message is not a TNEF stream.");
                ++counts["embedded_messages"];
            } else if (storageLike) {
                item.payload = Payload::oleObject;
                item.data = in.rest();
                ++counts["ole_objects"];
            } else {
                item.data = object->value;
                ++counts["objects_of_unknown_interface"];
            }
            if (attachment.data && !attachment.data->empty()) ++counts["placeholder_data_not_carried"];
        } else if (const auto* bytes = list.find(property::attachData, type::binary);
                   bytes && !(bytes->value.empty() && attachment.data && !attachment.data->empty())) {
            item.data = bytes->value;
            if (attachment.data && !std::equal(attachment.data->begin(), attachment.data->end(), item.data.begin(), item.data.end()))
                ++counts["placeholder_data_not_carried"];
        } else if (attachment.data) {
            item.data = *attachment.data;
        } else if (method == 2 || method == 3 || method == 4 || method == 7) {
            ++counts["attachments_by_reference_not_carried"];
            continue;
        } else if (attachment.hasProperties) {
            ++counts["attachments_without_data"];
        } else {
            Fail("truncated", "The message ends inside an attachment.");
        }
        item.mediaType = texts.line(list, property::attachMimeTag);
        // An embedded object is best known by its display name; its title is a placeholder.
        std::string name;
        const auto use = [&](auto&& source, bool title) {
            if (name.empty()) name = SafeName(source(), title, counts);
        };
        const auto displayName = [&] { return texts.line(list, property::displayName); };
        use([&] { return texts.line(list, property::attachLongFilename); }, false);
        if (item.payload != Payload::file) use(displayName, true);
        use([&] { return texts.line(attachment.transportName); }, false);
        // The attribute and the 8.3 property are short names; the display name is often the full one.
        use([&] { return texts.line(attachment.title); }, false);
        use([&] { return texts.line(list, property::attachFilename); }, false);
        use(displayName, true);
        if (name.empty()) {
            name = "attachment-" + std::to_string(number) + (item.payload == Payload::message ? "" : std::string(ExtensionFor(item.mediaType)));
            ++counts["attachments_named_by_position"];
        }
        item.name = std::move(name);
        item.modified = Modified(attachment);
        items.push_back(std::move(item));
    }
    return items;
}

// Properties whose content reaches the output, so that the rest can be counted.
bool Carried(const Property& item, bool attachment) {
    if (item.named || item.multiple) return false;
    switch (item.id) {
        case property::body: case property::bodyHtml: case property::rtfCompressed: case property::internetCodePage: return !attachment;
        case property::attachData: case property::attachLongFilename: case property::attachFilename: case property::displayName:
        case property::attachMimeTag: case property::attachMethod: case property::lastModified: return attachment;
        default: return false;
    }
}
void CountProperties(const Message& message, bool subjectCarried, Counts& counts) {
    const auto subject = [](std::uint16_t id) {
        return id == property::subject || id == property::subjectPrefix || id == property::normalizedSubject || id == property::conversationTopic;
    };
    for (const auto& item : message.properties.items)
        if (!Carried(item, false) && !(subjectCarried && !item.named && !item.multiple && subject(item.id))) ++counts["message_properties_not_carried"];
    for (const auto& attachment : message.attachments)
        for (const auto& item : attachment.properties.items)
            if (!Carried(item, true)) ++counts["attachment_properties_not_carried"];
}
void Merge(Counts& into, const Counts& from) {
    for (const auto& [name, count] : from) into[name] += count;
}
void Append(registry::Report& report, const Counts& counts) {
    for (const auto& [name, count] : counts)
        if (count || name == "attachments") report.push_back({name, std::to_string(count)});
    if (counts.contains("characters_replaced") || counts.contains("texts_in_unsupported_code_page")) report.push_back({"lossy_output", "true"});
}
void DescribeCodePage(registry::Report& report, const Message& message) {
    report.push_back({"code_page", std::to_string(message.codePage)});
    if (!message.codePageDeclared) report.push_back({"code_page_assumed", "true"});
}

// Unique within one directory, comparing ASCII letters without case.
class Names {
public:
    std::string add(const std::string& name, Counts& counts) {
        if (used_.insert(folded(name)).second) return name;
        const auto dot = ExtensionAt(name);
        auto& next = next_[folded(name)];
        for (std::uint64_t number = std::max<std::uint64_t>(next, 2);; ++number) {
            const auto candidate = name.substr(0, dot) + " (" + std::to_string(number) + ")" + name.substr(dot);
            if (!used_.insert(folded(candidate)).second) continue;
            next = number + 1;
            ++counts["duplicate_names_numbered"];
            return candidate;
        }
    }
    void remove(const std::string& name) { used_.erase(folded(name)); }

private:
    static std::string folded(std::string text) {
        for (auto& c : text)
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        return text;
    }
    std::set<std::string> used_;
    std::map<std::string, std::uint64_t> next_; // keeps many equal names linear
};

class ArchiveWriter {
public:
    ArchiveWriter(const Options& options, const Limits& limits, models::Archive& target)
        : options_(options), limits_(limits), target_(target), itemsLeft_(limits.maximumItems) {}

    // Appends the entries of one message below `prefix`; false when it has none.
    bool write(Bytes source, const std::string& prefix, std::uint32_t depth, Counts& counts, registry::Report* report) {
        const auto message = ParseMessage(source, options_.verifyChecksums, itemsLeft_);
        Merge(counts, message.counts);
        const Texts texts(message, options_.lossy, counts);
        const auto start = target_.entries.size();
        Names names;
        auto bodies = ReadBodies(message, texts, limits_.maximumModelBytes - bytes_);
        const auto body = [&](const char* name, const std::optional<std::string>& text) {
            if (text) add(prefix + names.add(name, counts), std::as_bytes(std::span(*text)), std::nullopt);
        };
        body("body.txt", bodies.text);
        body("body.html", bodies.html);
        body("body.rtf", bodies.rtf);
        CountProperties(message, false, counts);
        const auto items = ReadItems(message, texts, counts);
        counts["attachments"] += items.size();
        for (const auto& item : items) {
            const bool nested = item.payload == Payload::message || StartsWithSignature(item.data);
            if (nested && options_.expandEmbedded) {
                if (depth >= limits_.maximumDepth) ++counts["embedded_messages_below_depth_limit"];
                else if (expand(item, prefix, depth, names, counts)) continue;
            }
            auto name = item.name;
            if (item.payload == Payload::message && !lowerEndsWith(name, ".tnef")) name += ".tnef";
            add(prefix + names.add(name, counts), item.data, item.modified);
        }
        if (report) {
            DescribeCodePage(*report, message);
            report->push_back({"body_text", bodies.text ? "true" : "false"});
            report->push_back({"body_html", bodies.html ? "true" : "false"});
            if (bodies.html) report->push_back({"body_html_code_page", std::to_string(bodies.htmlCodePage)});
            report->push_back({"body_rtf", bodies.rtf ? "true" : "false"});
        }
        return target_.entries.size() > start;
    }

private:
    static bool lowerEndsWith(std::string_view text, std::string_view suffix) {
        if (text.size() < suffix.size()) return false;
        return std::equal(suffix.begin(), suffix.end(), text.end() - static_cast<std::ptrdiff_t>(suffix.size()),
            [](char a, char b) { return a == (b >= 'A' && b <= 'Z' ? static_cast<char>(b - 'A' + 'a') : b); });
    }
    void add(std::string path, Bytes data, std::optional<std::int64_t> modified) {
        if (target_.entries.size() >= limits_.maximumItems) Fail("item_limit", "The message holds more files than this conversion admits.");
        if (data.size() + path.size() > limits_.maximumModelBytes - bytes_)
            Fail("model_limit", "The files in this message are larger than this conversion admits.");
        bytes_ += data.size() + path.size();
        models::ArchiveEntry entry;
        entry.path = std::move(path);
        entry.hasModified = modified.has_value();
        entry.modifiedUnixSeconds = modified.value_or(0);
        entry.data.assign(data.begin(), data.end());
        target_.entries.push_back(std::move(entry));
    }
    // Opens an embedded message as a directory. One that cannot be read, or holds nothing, stays a file.
    bool expand(const Item& item, const std::string& prefix, std::uint32_t depth, Names& names, Counts& counts) {
        const auto entries = target_.entries.size();
        const auto bytes = bytes_;
        Counts nested, renamed;
        const auto name = names.add(item.name, renamed);
        try {
            if (write(item.data, prefix + name + "/", depth + 1, nested, nullptr)) {
                Merge(counts, nested);
                Merge(counts, renamed);
                ++counts["embedded_messages_expanded"];
                return true;
            }
        } catch (const Reject& reject) {
            if (reject.failure.code == "item_limit" || reject.failure.code == "model_limit") throw;
        }
        names.remove(name);
        target_.entries.resize(entries);
        bytes_ = bytes;
        ++counts["embedded_messages_not_expanded"];
        return false;
    }

    const Options& options_;
    const Limits& limits_;
    models::Archive& target_;
    std::uint64_t itemsLeft_, bytes_ = 0;
};

// UTF-8 text with LF line ends and no other control character than a tab.
std::string Clean(std::string_view text, Counts& counts) {
    std::string out;
    out.reserve(text.size());
    for (std::size_t at = 0; at < text.size(); ++at) {
        const auto c = static_cast<unsigned char>(text[at]);
        if (c == '\r') out += '\n';
        if (c == '\r' && at + 1 < text.size() && text[at + 1] == '\n') ++at;
        if (c == '\r') continue;
        if ((c < 0x20 && c != '\n' && c != '\t') || c == 0x7f) ++counts["control_characters_removed"];
        else out += text[at];
    }
    return out;
}
document::Block TextBlock(document::BlockKind kind, std::string text) {
    document::Block block;
    block.kind = kind;
    document::Run run;
    run.text = std::move(text);
    block.runs.push_back(std::move(run));
    return block;
}
void AppendParagraphs(const std::string& text, std::uint64_t maximumBlocks, document::Document& target) {
    std::string paragraph;
    const auto flush = [&] {
        if (paragraph.empty()) return;
        paragraph.pop_back(); // the line end that closes the paragraph
        if (target.blocks.size() >= maximumBlocks) Fail("item_limit", "The message body holds more paragraphs than this conversion admits.");
        target.blocks.push_back(TextBlock(document::BlockKind::paragraph, std::move(paragraph)));
        paragraph.clear();
    };
    for (std::size_t at = 0; at < text.size();) {
        const auto end = std::min(text.find('\n', at), text.size());
        const auto line = std::string_view(text).substr(at, end - at);
        if (line.find_first_not_of(" \t") == std::string_view::npos) {
            flush();
        } else {
            paragraph += line;
            paragraph += '\n';
        }
        at = end + 1;
    }
    flush();
}
}

bool LooksLikeTnef(Bytes bytes) noexcept {
    return bytes.size() >= 6 && bytes[0] == std::byte{0x78} && bytes[1] == std::byte{0x9f} && bytes[2] == std::byte{0x3e}
        && bytes[3] == std::byte{0x22};
}

ArchiveResult ReadTnefArchive(Bytes source, const Options& options, const Limits& limits) {
    return Guarded<ArchiveResult>([&](ArchiveResult& result) {
        if (source.size() > limits.maximumSourceBytes) Fail("source_limit", "The message is larger than this conversion admits.");
        Counts counts;
        ArchiveWriter writer(options, limits, result.value);
        if (!writer.write(source, "", 0, counts, &result.report))
            Fail("no_content", counts["attachments_by_reference_not_carried"]
                ? "The message only refers to files stored elsewhere; it holds no attachment and no body."
                : "The message holds no attachment and no body.");
        result.report.push_back({"entries", std::to_string(result.value.entries.size())});
        Append(result.report, counts);
    });
}

DocumentResult ReadTnefDocument(Bytes source, const Options& options, const Limits& limits) {
    return Guarded<DocumentResult>([&](DocumentResult& result) {
        if (source.size() > limits.maximumSourceBytes) Fail("source_limit", "The message is larger than this conversion admits.");
        auto itemsLeft = limits.maximumItems;
        const auto message = ParseMessage(source, options.verifyChecksums, itemsLeft);
        auto counts = message.counts;
        const Texts texts(message, options.lossy, counts);
        auto& blocks = result.value.blocks;
        if (auto subject = Clean(texts.subject(), counts); !subject.empty()) {
            std::replace(subject.begin(), subject.end(), '\n', ' ');
            blocks.push_back(TextBlock(document::BlockKind::heading, std::move(subject)));
            blocks.back().level = 1;
        }
        CountProperties(message, true, counts);
        const auto items = ReadItems(message, texts, counts);
        counts["attachments"] += items.size();
        if (!items.empty()) {
            const auto cell = [](std::string text) {
                document::Cell runs;
                if (text.empty()) return runs;
                document::Run run;
                run.text = std::move(text);
                runs.push_back(std::move(run));
                return runs;
            };
            document::Block table;
            table.kind = document::BlockKind::table;
            table.rows.push_back({cell("Attachment"), cell("Bytes"), cell("Type")});
            for (const auto& item : items) {
                auto kind = Clean(item.mediaType, counts);
                std::replace(kind.begin(), kind.end(), '\n', ' ');
                if (kind.empty() && item.payload == Payload::message) kind = "embedded message";
                if (kind.empty() && item.payload == Payload::oleObject) kind = "embedded object";
                table.rows.push_back({cell(item.name), cell(std::to_string(item.data.size())), cell(std::move(kind))});
            }
            blocks.push_back(std::move(table));
            counts["attachment_contents_not_carried"] += items.size();
        }
        // The first body form that yields text wins; the others say the same thing.
        const auto bodies = ReadBodies(message, texts, limits.maximumModelBytes);
        const auto before = blocks.size();
        std::string used = "none";
        if (bodies.text) {
            AppendParagraphs(Clean(*bodies.text, counts), limits.maximumItems, result.value);
            if (blocks.size() > before) used = "text";
        }
        if (bodies.html && used == "none") {
            const auto html = DecodeText(std::as_bytes(std::span(*bodies.html)), bodies.htmlCodePage, options.lossy, counts);
            AppendHtmlBlocks(html, limits.maximumItems, limits.maximumModelBytes, result.value, counts);
            if (blocks.size() > before) used = "html";
        }
        if (bodies.rtf && used == "none") {
            document::ExtractOptions extract;
            extract.maximumSourceBytes = limits.maximumModelBytes;
            extract.maximumTextBytes = limits.maximumModelBytes;
            extract.maximumBlocks = limits.maximumItems;
            auto extracted = document::ExtractRtf(std::as_bytes(std::span(*bodies.rtf)), extract);
            if (!extracted) Fail(std::string(document::ErrorCode(extracted.error)), std::string(document::ErrorMessage(extracted.error)));
            if (extracted.document.blocks.size() > limits.maximumItems - std::min<std::uint64_t>(blocks.size(), limits.maximumItems))
                Fail("item_limit", "The message body holds more paragraphs than this conversion admits.");
            for (auto& block : extracted.document.blocks) blocks.push_back(std::move(block));
            if (blocks.size() > before) used = "rtf";
        }
        if (blocks.empty()) Fail("no_content", "The message holds no subject, no attachment and no body.");
        DescribeCodePage(result.report, message);
        result.report.push_back({"body_source", used});
        Append(result.report, counts);
    });
}
} // namespace arken::fmt::tnef
