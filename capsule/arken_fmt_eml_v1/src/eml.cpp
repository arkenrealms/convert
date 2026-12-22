#include "detail.hpp"
#include <algorithm>
#include <set>

namespace arken::fmt::eml {
namespace detail {
namespace {
namespace document = arken::document::v1;
namespace models = arken::file_conversion::v1::models;

bool TextLeaf(const Part& part) { return part.type == "text/plain" || part.type == "text/html"; }
// What the reader of the message sees: body parts in order, and the alternatives not chosen.
struct Selection { std::vector<std::size_t> shown, alternates; };

class Selector {
public:
    Selector(const Message& message, bool preferHtml) : message_(message), preferHtml_(preferHtml) {}
    // Recursion is bounded by Limits::maximumDepth.
    Selection Select(std::size_t index) const {
        const auto& part = message_.parts[index];
        Selection result;
        if (!part.container) {
            if (BodyLeaf(part, index)) result.shown.push_back(index);
            return result;
        }
        std::vector<Selection> children;
        for (const auto child : part.children) children.push_back(Select(child));
        std::size_t chosen = children.size();
        if (part.type == "multipart/alternative") {
            const std::string_view preferred = preferHtml_ ? "text/html" : "text/plain";
            for (std::size_t i = 0; i < children.size() && chosen == children.size(); ++i)
                if (Visible(children[i], preferred, preferred)) chosen = i;
            for (std::size_t i = children.size(); i-- && chosen == children.size();) // the last one is the richest
                if (Visible(children[i], "text/plain", "text/html")) chosen = i;
            for (std::size_t i = 0; i < children.size() && chosen == children.size(); ++i)
                if (!children[i].shown.empty()) chosen = i;
        }
        for (std::size_t i = 0; i < children.size(); ++i) {
            auto& target = chosen == children.size() || chosen == i ? result.shown : result.alternates;
            target.insert(target.end(), children[i].shown.begin(), children[i].shown.end());
            result.alternates.insert(result.alternates.end(), children[i].alternates.begin(), children[i].alternates.end());
        }
        return result;
    }

private:
    [[nodiscard]] bool BodyLeaf(const Part& part, std::size_t index) const {
        if (!TextLeaf(part) || part.attachment) return false;
        // A named text part is a file, unless it stands where the body does.
        return part.name.empty() || index == 0 || part.position == 0 || message_.parts[part.parent].type == "multipart/alternative";
    }
    // Every part has one of the two types and one of them has visible content.
    [[nodiscard]] bool Visible(const Selection& s, std::string_view a, std::string_view b) const {
        bool visible = false;
        for (const auto index : s.shown) {
            const auto& part = message_.parts[index];
            if (part.type != a && part.type != b) return false;
            visible = visible || !part.blank;
        }
        return visible;
    }
    const Message& message_;
    bool preferHtml_;
};

std::string MetaCharset(std::string_view html) {
    const auto head = Lowered(html.substr(0, 1024));
    const auto at = head.find("charset=");
    if (at == std::string::npos) return {};
    auto label = CharsetName(std::string_view(head).substr(at + 8));
    return label.starts_with("utf-16") ? "utf-8" : label; // readable here as ASCII, so it is not UTF-16
}
std::string BodyText(Context& context, const Part& part) {
    const auto it = part.contentType.raw.find("charset");
    const auto extended = part.contentType.text.find("charset");
    std::string label = it != part.contentType.raw.end() ? it->second : extended != part.contentType.text.end() ? extended->second : "";
    if (CharsetName(label).empty() && part.type == "text/html") label = MetaCharset(part.data);
    context.charge(std::uint64_t(part.data.size()) * 3); // the widest growth: one byte to three
    auto text = DecodeCharset(part.data, label, context.options.lossy);
    if (text.status == TextStatus::unsupported)
        context.defect("texts_with_replaced_characters", "unsupported_charset",
            "The message text uses the charset '" + CharsetName(label) + "', which is not supported (option lossy=true replaces its non-ASCII characters).");
    if (text.status == TextStatus::corrupt)
        context.defect("texts_with_replaced_characters", "corrupt_text",
            "The message text is not valid in its declared charset '" + CharsetName(label) + "' (option lossy=true replaces the damaged characters).");
    if (text.guessed) context.count("undeclared_8bit_texts");
    if (text.relabelled) context.count("latin1_read_as_windows1252");
    return std::move(text.text);
}

// RFC 3676: joins soft-broken lines of format=flowed text.
std::string Unflow(std::string_view s, bool deleteSpace) {
    std::string out;
    bool joining = false;
    std::size_t depth = 0;
    for (std::size_t at = 0; at < s.size();) {
        const auto end = std::min(s.find('\n', at), s.size());
        auto line = s.substr(at, end - at);
        at = end + 1;
        const auto quotes = std::min(line.find_first_not_of('>'), line.size());
        line.remove_prefix(quotes);
        if (line.starts_with(" ")) line.remove_prefix(1); // space-stuffing
        const bool signature = line == "-- ";
        if (joining && (quotes != depth || signature)) { out.push_back('\n'); joining = false; }
        if (!joining && quotes) { out.append(quotes, '>'); out.push_back(' '); }
        depth = quotes;
        joining = !signature && line.ends_with(" ");
        if (joining && deleteSpace) line.remove_suffix(1);
        out.append(line);
        if (!joining) out.push_back('\n');
    }
    return out;
}
void AppendPlain(Context& context, const Part& part, std::string_view decoded, document::Document& target) {
    auto text = CleanText(context, decoded);
    if (const auto it = part.contentType.raw.find("format"); it != part.contentType.raw.end() && EqualsNoCase(it->second, "flowed")) {
        const auto space = part.contentType.raw.find("delsp");
        text = Unflow(text, space != part.contentType.raw.end() && EqualsNoCase(space->second, "yes"));
    }
    std::string paragraph;
    const auto flush = [&] {
        if (paragraph.empty()) return;
        document::Block block;
        context.charge(sizeof(document::Run) + paragraph.size());
        block.runs.push_back({std::move(paragraph), {}, false, false});
        AddBlock(context, target, std::move(block));
        paragraph.clear();
    };
    for (std::size_t at = 0; at < text.size();) {
        const auto end = std::min(text.find('\n', at), text.size());
        auto line = std::string_view(text).substr(at, end - at);
        at = end + 1;
        while (!line.empty() && (line.back() == ' ' || line.back() == '\t')) line.remove_suffix(1);
        if (line.empty()) { flush(); continue; }
        if (!paragraph.empty()) paragraph.push_back('\n');
        paragraph.append(line);
    }
    flush();
}

bool Contains(std::string_view s, std::string_view what) { return s.find(what) != std::string_view::npos; }
// Counts what the caller must know about the structure; nothing is decrypted or verified.
void Survey(Context& context, const Message& message) {
    static constexpr std::string_view enveloped("\x2a\x86\x48\x86\xf7\x0d\x01\x07\x03", 9), signedData("\x2a\x86\x48\x86\xf7\x0d\x01\x07\x02", 9);
    for (const auto& part : message.parts) {
        if (part.type == "multipart/encrypted") context.count("encrypted_parts_not_decrypted");
        if (part.type == "multipart/signed") context.count("signatures_not_verified");
        if (part.container) continue;
        if (part.type == "application/pkcs7-mime" || part.type == "application/x-pkcs7-mime") {
            const auto start = std::string_view(part.data).substr(0, 40);
            const auto it = part.contentType.raw.find("smime-type");
            const auto kind = it == part.contentType.raw.end() ? std::string() : Lowered(it->second);
            const bool opaque = Contains(start, signedData) || (!Contains(start, enveloped) && (kind == "signed-data" || kind == "certs-only" || kind == "compressed-data" || kind == "signed-receipt"));
            context.count(opaque ? "smime_signed_parts_not_unpacked" : "encrypted_parts_not_decrypted");
        }
        if (TextLeaf(part) && Contains(part.data, "-----BEGIN PGP MESSAGE-----")) context.count("encrypted_parts_not_decrypted");
        if (part.type == "application/ms-tnef" || part.type == "application/vnd.ms-tnef") context.count("tnef_parts_not_unpacked");
        if (part.type == "message/partial") context.count("partial_messages");
        if (part.type == "message/external-body") context.count("external_bodies_not_fetched");
    }
}

struct FileName { std::string_view type, extension; };
constexpr FileName extensions[] = {{"text/plain", "txt"}, {"text/html", "html"}, {"text/calendar", "ics"}, {"text/csv", "csv"}, {"text/xml", "xml"},
    {"text/css", "css"}, {"text/markdown", "md"}, {"text/richtext", "rtx"}, {"text/enriched", "txt"}, {"text/rtf", "rtf"}, {"application/rtf", "rtf"}, {"text/vcard", "vcf"},
    {"text/x-vcard", "vcf"}, {"text/x-amp-html", "html"}, {"text/rfc822-headers", "txt"}, {"message/delivery-status", "txt"},
    {"message/disposition-notification", "txt"}, {"message/partial", "txt"}, {"message/external-body", "txt"}, {"message/rfc822", "eml"}, {"message/global", "eml"},
    {"image/jpeg", "jpg"}, {"image/jpg", "jpg"}, {"image/pjpeg", "jpg"}, {"image/png", "png"}, {"image/x-png", "png"}, {"image/gif", "gif"}, {"image/bmp", "bmp"},
    {"image/webp", "webp"}, {"image/tiff", "tiff"}, {"image/svg+xml", "svg"}, {"image/heic", "heic"}, {"application/pdf", "pdf"}, {"application/zip", "zip"},
    {"application/x-zip-compressed", "zip"}, {"application/gzip", "gz"}, {"application/json", "json"}, {"application/xml", "xml"}, {"application/ics", "ics"}, {"application/msword", "doc"},
    {"application/vnd.ms-excel", "xls"}, {"application/vnd.ms-powerpoint", "ppt"},
    {"application/vnd.openxmlformats-officedocument.wordprocessingml.document", "docx"},
    {"application/vnd.openxmlformats-officedocument.spreadsheetml.sheet", "xlsx"},
    {"application/vnd.openxmlformats-officedocument.presentationml.presentation", "pptx"},
    {"application/ms-tnef", "tnef"}, {"application/vnd.ms-tnef", "tnef"}, {"application/pkcs7-mime", "p7m"}, {"application/x-pkcs7-mime", "p7m"},
    {"application/pkcs7-signature", "p7s"}, {"application/x-pkcs7-signature", "p7s"}, {"application/pgp-signature", "asc"},
    {"application/pgp-encrypted", "txt"}, {"application/pgp-keys", "asc"}, {"audio/mpeg", "mp3"}, {"audio/wav", "wav"}, {"audio/x-wav", "wav"},
    {"audio/basic", "au"}, {"audio/ogg", "ogg"}, {"video/mp4", "mp4"}, {"video/mpeg", "mpg"}, {"video/quicktime", "mov"}};
bool Embedded(const Part& part) { return part.type == "message/rfc822" || part.type == "message/global"; }

// Unique, portable entry names. The input is UTF-8 without control characters.
class Names {
public:
    std::string Reserve(std::string_view name) { used_.insert(Lowered(name)); return std::string(name); }
    std::string Unique(Context& context, const Part& part, std::size_t number) {
        std::string name = Sanitised(part.name);
        if (!part.name.empty() && name != part.name) context.count("names_sanitised");
        if (name.empty()) {
            std::string_view extension = "bin";
            for (const auto& known : extensions)
                if (known.type == part.type) extension = known.extension;
            name = (Embedded(part) ? "message-" : "part-") + std::to_string(number) + "." + std::string(extension);
        } else if (Embedded(part) && !Lowered(name).ends_with(".eml")) name += ".eml";
        if (used_.insert(Lowered(name)).second) return name;
        context.count("names_made_unique");
        const auto dot = name.rfind('.');
        const auto stem = name.substr(0, dot == 0 ? std::string::npos : dot);
        const auto extension = name.substr(stem.size());
        auto& next = suffix_[Lowered(name)];
        if (next < 2) next = 2;
        for (;; ++next) {
            auto candidate = stem + " (" + std::to_string(next) + ")" + extension;
            if (used_.insert(Lowered(candidate)).second) return candidate;
        }
    }

private:
    static std::string Sanitised(std::string_view s) {
        std::string out;
        for (std::size_t i = 0; i < s.size(); ++i) {
            const char c = s[i];
            if (static_cast<unsigned char>(c) < 0x20 || c == 0x7f || std::string_view("/\\:*?\"<>|").find(c) != std::string_view::npos) { out.push_back('_'); continue; }
            // Direction overrides and isolates (U+200E/F, U+202A..E, U+2066..9) and line separators disguise names.
            if (c == '\xe2' && i + 2 < s.size()) {
                const auto a = static_cast<unsigned char>(s[i + 1]), b = static_cast<unsigned char>(s[i + 2]);
                if ((a == 0x80 && (b == 0x8e || b == 0x8f || (b >= 0xa8 && b <= 0xae))) || (a == 0x81 && b >= 0xa6 && b <= 0xa9)) { out.push_back('_'); i += 2; continue; }
            }
            out.push_back(c);
        }
        while (!out.empty() && (out.back() == '.' || out.back() == ' ')) out.pop_back();
        out.erase(0, std::min(out.find_first_not_of(' '), out.size()));
        const auto stem = Lowered(std::string_view(out).substr(0, out.find('.')));
        const bool device = stem == "con" || stem == "prn" || stem == "aux" || stem == "nul"
            || (stem.size() == 4 && (stem.starts_with("com") || stem.starts_with("lpt")) && stem[3] >= '1' && stem[3] <= '9');
        if (device) out.insert(out.begin(), '_');
        constexpr std::size_t maximum = 180;
        if (out.size() > maximum) {
            const auto dot = out.rfind('.');
            const auto extension = dot != std::string::npos && out.size() - dot <= 20 ? out.substr(dot) : std::string();
            auto keep = maximum - extension.size();
            while (keep && (static_cast<unsigned char>(out[keep]) & 0xc0) == 0x80) --keep;
            out = out.substr(0, keep) + extension;
        }
        return out;
    }
    std::set<std::string> used_;
    std::map<std::string, std::size_t> suffix_;
};

std::vector<std::byte> ToBytes(std::string_view s) {
    const auto view = std::as_bytes(std::span(s.data(), s.size()));
    return {view.begin(), view.end()};
}
void Totals(registry::Report& report, const Message& message, std::size_t files) {
    report.emplace_back("parts", std::to_string(message.parts.size()));
    report.emplace_back("attachments", std::to_string(files));
}
}
}

DocumentResult ReadDocument(Bytes source, const Options& options, const Limits& limits) {
    using namespace detail;
    DocumentResult result;
    try {
        Context context{options, limits, {}, 0, false};
        const auto message = ParseMessage(context, View(source));
        Survey(context, message);
        const auto& root = message.parts[0];
        const auto header = [&](std::string_view name) {
            std::string value;
            for (const auto& field : root.headers) {
                if (!EqualsNoCase(field.name, name)) continue;
                if (!value.empty() && (name == "subject" || name == "Date")) { // one is allowed; the first counts
                    context.count("repeated_headers_not_shown");
                    continue;
                }
                context.charge(std::uint64_t(field.value.size()) * 3);
                const auto text = DecodeHeader(context, field.value, false);
                if (!value.empty() && !text.empty()) value += ", ";
                value += text;
            }
            return value;
        };
        const auto run = [](std::string text, bool bold = false) { return document::Cell{document::Run{std::move(text), {}, bold, false}}; };
        auto& target = result.document;
        document::Block heading;
        heading.kind = document::BlockKind::heading;
        heading.level = 1;
        auto subject = header("subject");
        if (subject.empty()) {
            subject = "(no subject)";
            result.report.emplace_back("subject_missing", "true");
        }
        heading.runs = run(std::move(subject));
        AddBlock(context, target, std::move(heading));
        document::Block fields;
        fields.kind = document::BlockKind::table;
        for (const char* name : {"From", "To", "Cc", "Date", "Reply-To"})
            if (auto value = header(name); !value.empty()) fields.rows.push_back({run(name, true), run(std::move(value))});
        if (!fields.rows.empty()) AddBlock(context, target, std::move(fields));

        const auto selection = Selector(message, options.preferHtml).Select(0);
        std::vector<bool> body(message.parts.size());
        for (const auto index : selection.shown) {
            const auto& part = message.parts[index];
            body[index] = true;
            const auto text = BodyText(context, part);
            if (part.type == "text/html") AppendHtml(context, CleanText(context, text), target);
            else AppendPlain(context, part, text, target);
        }
        for (const auto index : selection.alternates) body[index] = true;
        document::Block files;
        files.kind = document::BlockKind::table;
        for (std::size_t i = 0; i < message.parts.size(); ++i) {
            const auto& part = message.parts[i];
            if (part.container || body[i]) continue;
            if (files.rows.empty()) files.rows.push_back({run("Attachment", true), run("Type", true), run("Size (bytes)", true)});
            context.charge(sizeof(document::Row) + 3 * (sizeof(document::Cell) + sizeof(document::Run)) + part.name.size() + part.type.size());
            files.rows.push_back({run(part.name.empty() ? "(unnamed)" : part.name), run(part.type), run(std::to_string(part.data.size()))});
        }
        Totals(result.report, message, files.rows.empty() ? 0 : files.rows.size() - 1);
        if (!files.rows.empty()) AddBlock(context, target, std::move(files));
        result.report.emplace_back("body_parts", std::to_string(selection.shown.size()));
        result.report.emplace_back("alternative_bodies_not_shown", std::to_string(selection.alternates.size()));
        std::size_t hidden = 0;
        for (const auto& field : root.headers) {
            bool shown = false;
            for (const char* name : {"subject", "from", "to", "cc", "date", "reply-to"}) shown = shown || EqualsNoCase(field.name, name);
            hidden += !shown;
        }
        result.report.emplace_back("headers_not_shown", std::to_string(hidden));
        context.append(result.report);
    } catch (const Stop& stop) {
        result = {};
        result.failure = stop.failure;
    }
    return result;
}

ArchiveResult ReadArchive(Bytes source, const Options& options, const Limits& limits) {
    using namespace detail;
    ArchiveResult result;
    try {
        Context context{options, limits, {}, 0, false};
        auto message = ParseMessage(context, View(source));
        Survey(context, message);
        auto& entries = result.archive.entries;
        const auto add = [&](std::string path, std::vector<std::byte> data) {
            models::ArchiveEntry entry;
            entry.path = std::move(path);
            entry.data = std::move(data);
            entries.push_back(std::move(entry));
        };
        Names names;
        std::string headers;
        for (const auto& field : message.parts[0].headers) {
            context.charge(field.name.size() + 3 + std::uint64_t(field.value.size()) * 3);
            headers += field.name + ": " + DecodeHeader(context, field.value, true) + "\n";
        }
        add(names.Reserve("headers.txt"), ToBytes(headers));
        names.Reserve("body.txt");
        names.Reserve("body.html");
        const auto selection = Selector(message, false).Select(0);
        std::vector<bool> body(message.parts.size());
        for (const auto* list : {&selection.shown, &selection.alternates})
            for (const auto index : *list) body[index] = true;
        bool plain = false, html = false;
        std::size_t files = 0, number = 0, contentIds = 0;
        for (std::size_t i = 0; i < message.parts.size(); ++i) {
            auto& part = message.parts[i];
            if (part.container) continue;
            ++number;
            for (const auto& field : part.headers) contentIds += EqualsNoCase(field.name, "content-id");
            if (!body[i]) {
                ++files;
                auto path = names.Unique(context, part, number);
                add(std::move(path), ToBytes(part.data));
                part.data = {};
                continue;
            }
            const bool isHtml = part.type == "text/html";
            auto text = UnixLines(BodyText(context, part));
            // The charset parameter is lost with the MIME header: a byte order mark makes browsers
            // read the UTF-8 text correctly whatever its <meta> says.
            if (isHtml && std::any_of(text.begin(), text.end(), [](char c) { return static_cast<unsigned char>(c) >= 0x80; })) text.insert(0, "\xef\xbb\xbf");
            auto& first = isHtml ? html : plain;
            if (!first) {
                first = true;
                add(isHtml ? "body.html" : "body.txt", ToBytes(text));
                if (!part.name.empty()) context.count("body_part_names_dropped");
            } else {
                context.count("further_body_parts");
                add(names.Unique(context, part, number), ToBytes(text));
            }
            part.data = {};
        }
        if (entries.size() > limits.maximumParts) Fail("part_limit", "The message has more parts than this conversion admits.");
        Totals(result.report, message, files);
        context.count("content_ids_dropped", contentIds);
        context.append(result.report);
    } catch (const Stop& stop) {
        result = {};
        result.failure = stop.failure;
    }
    return result;
}
} // namespace arken::fmt::eml
