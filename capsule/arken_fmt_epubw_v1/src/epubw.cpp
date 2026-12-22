#include "arken_fmt_epubw_v1/epubw.hpp"
#include "arken/digest/v1/digest.hpp"
#include "arken_document_extraction_v1/kit.hpp"
#include <algorithm>
#include <array>
#include <new>
#include <optional>

namespace arken::fmt::epubw {
namespace {
namespace document = arken::document::v1;
namespace kit = arken::document::v1::kit;
using document::Block;
using document::BlockKind;
using Runs = std::vector<document::Run>;

struct Fail { Error error; std::string option; };
[[noreturn]] void Throw(Error error, std::string option = {}) { throw Fail{error, std::move(option)}; }

constexpr std::string_view xmlDeclaration = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n";
constexpr std::size_t labelBytes = 1000;
constexpr std::uint64_t tocLabelBudget = 4ull * 1024 * 1024;
constexpr std::string_view stylesheet =
    "body { margin: 1em; line-height: 1.4; }\n"
    "h1, h2, h3, h4, h5, h6 { line-height: 1.2; page-break-after: avoid; break-after: avoid; }\n"
    "blockquote { margin: 1em 2em; }\n"
    "pre { white-space: pre-wrap; overflow-wrap: break-word; font-size: 0.9em; }\n"
    "pre, code { font-family: monospace; }\n"
    "table { border-collapse: collapse; margin: 1em 0; }\n"
    "th, td { border: 1px solid; padding: 0.2em 0.5em; text-align: start; vertical-align: top; }\n"
    "hr { margin: 1.5em 25%; }\n"
    ".ws { white-space: pre-wrap; }\n"
    "li.gap { list-style-type: none; }\n"
    "[hidden] { display: none; }\n";

bool Space(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }
bool Alpha(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
bool Digit(char c) { return c >= '0' && c <= '9'; }
bool Hex(char c) { return Digit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }
char Lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }
std::string Lowered(std::string_view s) {
    std::string out(s);
    for (auto& c : out) c = Lower(c);
    return out;
}
bool HasText(const Runs& runs) {
    for (const auto& run : runs)
        if (!std::all_of(run.text.begin(), run.text.end(), Space)) return true;
    return false;
}
// Strict UTF-8 sequence length at `at`, 0 when invalid; `code` receives the scalar value.
std::size_t DecodeUtf8(std::string_view s, std::size_t at, std::uint32_t& code) {
    const auto byte = [&](std::size_t i) { return static_cast<std::uint8_t>(s[i]); };
    const std::uint32_t lead = byte(at);
    if (lead < 0x80) { code = lead; return 1; }
    const std::size_t length = lead >= 0xf0 ? 4 : lead >= 0xe0 ? 3 : 2;
    if (lead < 0xc2 || lead > 0xf4 || s.size() - at < length) return 0;
    code = lead & (0x7fu >> length);
    for (std::size_t i = 1; i < length; ++i) {
        if ((byte(at + i) & 0xc0) != 0x80) return 0;
        code = (code << 6) | (byte(at + i) & 0x3fu);
    }
    if ((length == 3 && code < 0x800) || (length == 4 && code < 0x10000) || code > 0x10ffff
        || (code >= 0xd800 && code <= 0xdfff)) return 0;
    return length;
}
// Whether a label shows anything: not only white space, NBSP and zero-width characters.
bool Visible(std::string_view s) {
    for (std::size_t at = 0; at < s.size();) {
        std::uint32_t code = 0;
        const auto length = DecodeUtf8(s, at, code);
        if (!length) return true;
        if (code > 0x20 && !(code >= 0x7f && code <= 0xa0) && code != 0xad && code != 0x3000 && code != 0xfeff
            && !(code >= 0x2000 && code <= 0x200f) && !(code >= 0x2028 && code <= 0x202f) && !(code >= 0x205f && code <= 0x206f))
            return true;
        at += length;
    }
    return false;
}

// ---- Options ----
void CheckText(const std::string& value, std::size_t maximum, std::string_view name) {
    if (value.size() > maximum || !Visible(value) || !kit::EscapeXmlText(value)) Throw(Error::invalid_options, std::string(name));
}
// RFC 5646 well-formedness: the langtag grammar, private use and the irregular registered tags.
bool ValidLanguage(std::string_view tag) {
    if (tag.empty() || tag.size() > 64) return false;
    const auto lowered = Lowered(tag);
    for (const std::string_view known : {"en-gb-oed", "i-ami", "i-bnn", "i-default", "i-enochian", "i-hak", "i-klingon", "i-lux",
             "i-mingo", "i-navajo", "i-pwn", "i-tao", "i-tay", "i-tsu", "sgn-be-fr", "sgn-be-nl", "sgn-ch-de"})
        if (lowered == known) return true;
    std::vector<std::string_view> parts;
    for (std::size_t start = 0; start <= tag.size();) {
        const auto end = std::min(tag.find('-', start), tag.size());
        const auto part = tag.substr(start, end - start);
        if (part.empty() || part.size() > 8) return false;
        for (const char c : part)
            if (!Alpha(c) && !Digit(c)) return false;
        parts.push_back(part);
        start = end + 1;
    }
    const auto letters = [](std::string_view part) { return std::all_of(part.begin(), part.end(), Alpha); };
    const auto digits = [](std::string_view part) { return std::all_of(part.begin(), part.end(), Digit); };
    const auto privateUse = [](std::string_view part) { return part == "x" || part == "X"; };
    std::size_t at = 0;
    if (!privateUse(parts[0])) {
        if (parts[0].size() < 2 || !letters(parts[0])) return false;
        const bool extendable = parts[0].size() <= 3;
        ++at;
        for (int i = 0; extendable && i < 3 && at < parts.size() && parts[at].size() == 3 && letters(parts[at]); ++i) ++at;
        if (at < parts.size() && parts[at].size() == 4 && letters(parts[at])) ++at; // Script.
        if (at < parts.size() && ((parts[at].size() == 2 && letters(parts[at])) || (parts[at].size() == 3 && digits(parts[at])))) ++at; // Region.
        while (at < parts.size() && (parts[at].size() >= 5 || (parts[at].size() == 4 && Digit(parts[at][0])))) ++at; // Variants.
        while (at < parts.size() && parts[at].size() == 1 && !privateUse(parts[at])) { // Extensions.
            const auto singleton = at++;
            while (at < parts.size() && parts[at].size() >= 2) ++at;
            if (at == singleton + 1) return false;
        }
    }
    return at == parts.size() || (privateUse(parts[at]) && at + 1 < parts.size());
}
bool ValidTimestamp(std::string_view s) {
    constexpr std::string_view shape = "0000-00-00T00:00:00Z";
    if (s.size() != shape.size()) return false;
    for (std::size_t i = 0; i < s.size(); ++i)
        if (shape[i] == '0' ? !Digit(s[i]) : s[i] != shape[i]) return false;
    const auto number = [&](std::size_t at, std::size_t count) {
        int value = 0;
        for (std::size_t i = 0; i < count; ++i) value = value * 10 + (s[at + i] - '0');
        return value;
    };
    const int year = number(0, 4), month = number(5, 2), day = number(8, 2);
    if (year < 1 || month < 1 || month > 12 || day < 1) return false;
    constexpr int days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    const bool leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
    return day <= days[month - 1] + (month == 2 && leap ? 1 : 0) && number(11, 2) < 24 && number(14, 2) < 60 && number(17, 2) < 60;
}
bool RightToLeft(std::string_view language) {
    const auto primary = Lowered(language.substr(0, language.find('-')));
    for (const std::string_view rtl : {"ar", "arc", "ckb", "dv", "fa", "he", "ps", "sd", "ug", "ur", "yi"})
        if (primary == rtl) return true;
    return false;
}

// ---- Links ----
// An absolute http, https, ftp, mailto or tel reference as a valid URL string, or nothing
// (relative references, other schemes, invalid hosts). Characters a URL may not contain
// are percent-encoded.
bool ValidIpv4(std::string_view host) {
    int octets = 0;
    for (std::size_t start = 0; start <= host.size(); ++octets) {
        const auto end = std::min(host.find('.', start), host.size());
        const auto part = host.substr(start, end - start);
        if (part.empty() || part.size() > 3 || (part.size() > 1 && part[0] == '0') || !std::all_of(part.begin(), part.end(), Digit)) return false;
        if (part.size() == 3 && part > "255") return false;
        start = end + 1;
    }
    return octets == 4;
}
bool ValidIpv6(std::string_view host) {
    int groups = 0;
    bool compressed = false;
    std::size_t at = 0;
    if (host.substr(0, 2) == "::") { compressed = true; at = 2; }
    while (at < host.size()) {
        const auto end = std::min(host.find(':', at), host.size());
        const auto part = host.substr(at, end - at);
        if (end == host.size() && part.find('.') != std::string_view::npos) {
            if (!ValidIpv4(part)) return false;
            groups += 2;
            break;
        }
        if (part.empty() || part.size() > 4 || !std::all_of(part.begin(), part.end(), Hex)) return false;
        ++groups;
        if (end == host.size()) break;
        at = end + 1;
        if (at == host.size()) return false; // A single trailing colon.
        if (host[at] == ':') {
            if (compressed) return false;
            compressed = true;
            ++at;
        }
    }
    return compressed ? groups < 8 : groups == 8;
}
// Non-ASCII host characters: without the IDNA tables, the blocks of punctuation, symbols and
// compatibility forms that it disallows or maps to something else are refused.
bool HostCharacter(std::uint32_t code, bool labelStart) {
    return code >= 0xc0 && code != 0xd7 && code != 0xf7 && !(labelStart && code >= 0x300 && code <= 0x36f)
        && !(code >= 0x2000 && code <= 0x25ff) && !(code >= 0x2ff0 && code <= 0x3004) && !(code >= 0x3008 && code <= 0x3020)
        && !(code >= 0x3200 && code <= 0x33ff) && !(code >= 0xe000 && code <= 0xf8ff) && !(code >= 0xfe00 && code <= 0xffff)
        && code < 0xe0000;
}
bool ValidHost(std::string_view host) {
    if (!host.empty() && host.back() == '.') host.remove_suffix(1);
    std::string_view label;
    for (std::size_t start = 0; start <= host.size();) {
        const auto end = std::min(host.find('.', start), host.size());
        label = host.substr(start, end - start);
        if (label.empty() || Lowered(label) == "xn--") return false;
        for (std::size_t i = 0; i < label.size();) {
            std::uint32_t code = 0;
            const auto length = DecodeUtf8(label, i, code);
            if (!length || (code >= 0x80 && !HostCharacter(code, i == 0))) return false;
            if (code < 0x80 && !Alpha(label[i]) && !Digit(label[i]) && label[i] != '-' && label[i] != '_') return false;
            i += length;
        }
        start = end + 1;
    }
    // A host whose last label is a number is read as an IPv4 address.
    const bool number = std::all_of(label.begin(), label.end(), Digit)
        || (label.size() >= 2 && label[0] == '0' && Lower(label[1]) == 'x' && std::all_of(label.begin() + 2, label.end(), Hex));
    return !number || ValidIpv4(host);
}
bool ValidAuthority(std::string_view authority) {
    if (const auto at = authority.rfind('@'); at != std::string_view::npos) {
        for (const char c : authority.substr(0, at))
            if (!Alpha(c) && !Digit(c) && std::string_view("-._~!$&'()*+,;=:%").find(c) == std::string_view::npos) return false;
        authority.remove_prefix(at + 1);
    }
    std::string_view port;
    if (!authority.empty() && authority.front() == '[') {
        const auto end = authority.find(']');
        if (end == std::string_view::npos || !ValidIpv6(authority.substr(1, end - 1))) return false;
        port = authority.substr(end + 1);
    } else {
        const auto colon = authority.find(':');
        if (colon != std::string_view::npos) port = authority.substr(colon);
        if (!ValidHost(authority.substr(0, colon))) return false;
    }
    if (port.empty()) return true;
    if (port.front() != ':' || port.size() > 6) return false;
    std::uint32_t value = 0;
    for (const char c : port.substr(1)) {
        if (!Digit(c)) return false;
        value = value * 10 + static_cast<std::uint32_t>(c - '0');
    }
    return value <= 65535;
}
std::optional<std::string> UrlFor(std::string_view raw) {
    while (!raw.empty() && static_cast<std::uint8_t>(raw.front()) <= 0x20) raw.remove_prefix(1);
    while (!raw.empty() && static_cast<std::uint8_t>(raw.back()) <= 0x20) raw.remove_suffix(1);
    const auto colon = raw.substr(0, 8).find(':');
    if (colon == std::string_view::npos) return std::nullopt;
    const auto scheme = Lowered(raw.substr(0, colon));
    std::size_t at = colon + 1;
    if (scheme == "http" || scheme == "https" || scheme == "ftp") {
        if (raw.substr(at, 2) != "//") return std::nullopt;
        at += 2;
        const auto end = std::min(raw.find_first_of("/?#", at), raw.size());
        if (!ValidAuthority(raw.substr(at, end - at))) return std::nullopt;
        at = end;
    } else if (scheme != "mailto" && scheme != "tel") {
        return std::nullopt;
    } else if (at == raw.size()) {
        return std::nullopt;
    }
    std::string out(raw.substr(0, at));
    bool fragment = false;
    while (at < raw.size()) {
        const char c = raw[at];
        std::uint32_t code = 0;
        const auto length = DecodeUtf8(raw, at, code);
        bool keep = false;
        if (length > 1) {
            keep = code >= 0xa0 && (code & 0xfffe) != 0xfffe && !(code >= 0xfdd0 && code <= 0xfdef);
        } else if (length == 1) {
            if (c == '%') keep = raw.size() - at > 2 && Hex(raw[at + 1]) && Hex(raw[at + 2]);
            else if (c == '#') { keep = !fragment; fragment = true; }
            else keep = Alpha(c) || Digit(c) || std::string_view("-._~:/?@!$&'()*+,;=").find(c) != std::string_view::npos;
        }
        const auto count = std::max<std::size_t>(length, 1);
        if (keep) {
            out.append(raw.substr(at, count));
        } else {
            constexpr std::string_view digits = "0123456789ABCDEF";
            for (std::size_t i = 0; i < count; ++i) {
                const auto byte = static_cast<std::uint8_t>(raw[at + i]);
                out += '%';
                out += digits[byte >> 4];
                out += digits[byte & 15];
            }
        }
        at += count;
    }
    return out;
}

// ---- Identifier ----
class Hash {
public:
    void Number(std::uint64_t value) {
        std::array<std::byte, 8> bytes{};
        for (std::size_t i = 0; i < bytes.size(); ++i) bytes[i] = static_cast<std::byte>((value >> (8 * i)) & 0xff);
        Feed(bytes);
    }
    void Text(std::string_view text) { Number(text.size()); Feed(kit::AsBytes(text)); }
    void Content(const Runs& runs) {
        Number(runs.size());
        for (const auto& run : runs) {
            Text(run.text);
            Text(run.link);
            Number((run.bold ? 1u : 0u) | (run.italic ? 2u : 0u));
        }
    }
    // An RFC 9562 version 8 (custom) UUID from the first 16 digest bytes.
    [[nodiscard]] std::string Urn() const {
        const auto digest = hasher_.finalize();
        if (!digest) Throw(Error::internal);
        auto bytes = digest->bytes;
        bytes[6] = static_cast<std::uint8_t>((bytes[6] & 0x0f) | 0x80);
        bytes[8] = static_cast<std::uint8_t>((bytes[8] & 0x3f) | 0x80);
        std::string out = "urn:uuid:";
        constexpr std::string_view digits = "0123456789abcdef";
        for (std::size_t i = 0; i < 16; ++i) {
            if (i == 4 || i == 6 || i == 8 || i == 10) out += '-';
            out += digits[bytes[i] >> 4];
            out += digits[bytes[i] & 15];
        }
        return out;
    }
private:
    void Feed(std::span<const std::byte> bytes) { if (!hasher_.update(bytes)) Throw(Error::internal); }
    arken::digest::v1::Sha256Hasher hasher_;
};
std::string ContentIdentifier(const document::Document& model, const Options& options, std::string_view title) {
    Hash hash;
    hash.Text("arken-epubw-content-v1");
    hash.Text(title);
    hash.Text(options.author);
    hash.Text(options.language);
    hash.Number(model.blocks.size());
    for (const auto& block : model.blocks) {
        hash.Number(static_cast<std::uint64_t>(block.kind));
        hash.Number(block.level);
        hash.Number(block.ordered ? 1 : 0);
        hash.Text(block.language);
        hash.Content(block.runs);
        hash.Number(block.rows.size());
        for (const auto& row : block.rows) {
            hash.Number(row.size());
            for (const auto& cell : row) hash.Content(cell);
        }
    }
    return hash.Urn();
}

// ---- Writer ----
bool Written(const Block& block) {
    switch (block.kind) {
    case BlockKind::thematic_break: case BlockKind::list_item: return true; // An empty item still counts in its list.
    case BlockKind::table:
        return std::any_of(block.rows.begin(), block.rows.end(), [](const document::Row& row) { return !row.empty(); });
    default: return HasText(block.runs);
    }
}
class Book {
public:
    Book(const document::Document& model, const Options& options, const Limits& limits, Report& report)
        : model_(model), options_(options), limits_(limits), report_(report),
          zip_([&] {
              kit::ZipWriteOptions zip;
              zip.maximumOutputBytes = limits.maximumOutputBytes;
              return zip;
          }()) {}

    std::vector<std::byte> Run() {
        Plan();
        Zip(zip_.AddMimetype("application/epub+zip"));
        Member("META-INF/container.xml", std::string(xmlDeclaration)
            + "<container version=\"1.0\" xmlns=\"urn:oasis:names:tc:opendocument:xmlns:container\">\n<rootfiles>\n"
              "<rootfile full-path=\"EPUB/package.opf\" media-type=\"application/oebps-package+xml\"/>\n</rootfiles>\n</container>\n");
        Member("EPUB/style.css", stylesheet);
        Chapters();
        Navigation();
        Ncx();
        Package();
        auto archive = zip_.Finish();
        Zip(archive.error);
        return std::move(archive.bytes);
    }

private:
    struct Entry { std::uint32_t level; std::string label, href; };
    struct List { bool ordered; bool itemOpen; };

    static void Zip(document::Error error) {
        if (error == document::Error::none) return;
        if (error == document::Error::allocation_failed) Throw(Error::allocation_failed);
        if (error == document::Error::output_limit || error == document::Error::zip_size_limit) Throw(Error::output_limit);
        Throw(Error::internal);
    }
    void Budget(std::size_t pending) const {
        if (pending > limits_.maximumExpandedBytes - expanded_) Throw(Error::expanded_limit);
    }
    void Member(std::string_view name, std::string_view text) {
        Budget(text.size());
        expanded_ += text.size();
        Zip(zip_.Add(name, text));
    }
    // Generated text (labels) goes out clean: replacements are counted where the content is written.
    static void Escaped(std::string& out, std::string_view text) { (void)kit::AppendXmlText(out, text); }
    static void EscapedValue(std::string& out, std::string_view text) { (void)kit::AppendXmlAttribute(out, text); }

    // Plain text of a heading for navigation: white space collapsed, clipped.
    std::string Label(const Runs& runs) {
        std::string out;
        bool space = false, clipped = false;
        for (const auto& run : runs) {
            for (const char c : run.text) {
                if (Space(c)) { space = !out.empty(); continue; }
                if (space) out += ' ';
                space = false;
                out += c;
                if (out.size() > labelBytes + 4) { clipped = true; break; }
            }
            if (clipped) break;
        }
        if (clipped) {
            std::size_t end = labelBytes;
            while (end > labelBytes - 4 && (static_cast<std::uint8_t>(out[end]) & 0xc0) == 0x80) --end;
            out.resize(end);
            out += "\xe2\x80\xa6";
            ++report_.labelsClipped;
        }
        return Visible(out) ? out : "Untitled";
    }

    void Plan() {
        if (model_.blocks.size() > limits_.maximumBlocks) Throw(Error::block_limit);
        const Block* firstHeading = nullptr;
        std::uint64_t splits = 0, written = 0;
        for (const auto& block : model_.blocks) {
            const auto kind = static_cast<unsigned>(block.kind);
            if (kind > static_cast<unsigned>(BlockKind::code_block)
                || (block.kind == BlockKind::heading && (block.level < 1 || block.level > 6))
                || (block.kind == BlockKind::list_item && block.level > 8)) Throw(Error::invalid_document);
            if (!Written(block)) continue;
            if (block.kind != BlockKind::list_item || HasText(block.runs)) ++written;
            if (block.kind != BlockKind::heading) continue;
            if (!firstHeading) firstHeading = &block;
            if (block.level <= options_.splitLevel) ++splits;
        }
        if (!written) Throw(Error::empty_document);
        stride_ = std::max<std::uint64_t>(1, (splits + limits_.maximumChapters - 1) / limits_.maximumChapters);
        tocLevel_ = std::max(options_.tocDepth, options_.splitLevel);
        headless_ = firstHeading == nullptr;
        topLevel_ = firstHeading ? firstHeading->level : 1;
        title_ = !options_.title.empty() ? options_.title : firstHeading ? Label(firstHeading->runs) : "Untitled";
        rtl_ = RightToLeft(options_.language);
        identifier_ = options_.identifier.empty() ? ContentIdentifier(model_, options_, title_) : options_.identifier;
        report_.title = title_;
        report_.identifier = identifier_;
        report_.direction = rtl_ ? "rtl" : "ltr";
    }

    // ---- Content documents ----
    static std::string ChapterName(std::size_t number) {
        auto digits = std::to_string(number);
        if (digits.size() < 4) digits.insert(0, 4 - digits.size(), '0');
        return "text/chapter-" + digits + ".xhtml";
    }
    void Document(std::string& out, std::string_view title, std::string_view css) const {
        out += xmlDeclaration;
        out += "<!DOCTYPE html>\n<html xmlns=\"http://www.w3.org/1999/xhtml\" xmlns:epub=\"http://www.idpf.org/2007/ops\" lang=\"";
        EscapedValue(out, options_.language);
        out += "\" xml:lang=\"";
        EscapedValue(out, options_.language);
        out += rtl_ ? "\" dir=\"rtl\">\n<head>\n<title>" : "\">\n<head>\n<title>";
        Escaped(out, title);
        out += "</title>\n<link rel=\"stylesheet\" type=\"text/css\" href=\"";
        out += css;
        out += "\"/>\n</head>\n";
    }
    void CloseContainers() {
        while (!lists_.empty()) CloseList();
        if (quote_) body_ += "</blockquote>\n";
        quote_ = false;
    }
    void CloseList() {
        if (lists_.back().itemOpen) body_ += "</li>\n";
        body_ += lists_.back().ordered ? "</ol>\n" : "</ul>\n";
        lists_.pop_back();
    }
    void FinishChapter() {
        if (body_.empty()) return;
        CloseContainers();
        std::string page;
        page.reserve(body_.size() + 1024);
        Document(page, chapterTitle_.empty() ? title_ : chapterTitle_, "../style.css");
        page += "<body>\n";
        page += body_;
        page += "</body>\n</html>\n";
        const auto name = ChapterName(++report_.chapters);
        Member("EPUB/" + name, page);
        body_.clear();
        chapterTitle_.clear();
    }
    void Chapters() {
        std::uint64_t splitIndex = 0, headingIndex = 0, tocLabels = 0;
        for (const auto& block : model_.blocks) {
            if (!Written(block)) { ++report_.emptyBlocksDropped; continue; }
            const bool heading = block.kind == BlockKind::heading;
            bool starts = false;
            if (heading && block.level <= options_.splitLevel) {
                starts = splitIndex++ % stride_ == 0;
                if (!starts) ++report_.chaptersMerged;
            }
            if (starts) {
                FinishChapter();
            } else if (body_.size() > limits_.softChapterBytes
                && !(block.kind == BlockKind::list_item && !lists_.empty())
                && !(block.kind == BlockKind::block_quote && quote_)) {
                FinishChapter(); // The rest continues in a file that navigation does not list.
                ++report_.chapterContinuations;
            }
            const bool first = body_.empty() && report_.chapters == 0;
            if (first && !heading) {
                // Content before the first chapter heading is listed too. Its title is a hidden
                // heading, so readers that borrow missing titles from the navigation add nothing.
                chapterTitle_ = headless_ || !options_.title.empty() ? title_ : "Front matter";
                body_ += "<h1 hidden=\"hidden\">";
                Escaped(body_, chapterTitle_);
                body_ += "</h1>\n";
                toc_.push_back(Entry{topLevel_, chapterTitle_, ChapterName(1)});
            }
            std::string id;
            if (heading) {
                ++headingIndex;
                if (first || block.level <= tocLevel_) {
                    if (starts || first || (toc_.size() < limits_.maximumTocEntries && tocLabels < tocLabelBudget)) {
                        auto label = Label(block.runs);
                        tocLabels += label.size();
                        if (body_.empty()) chapterTitle_ = label;
                        id = "h" + std::to_string(headingIndex);
                        toc_.push_back(Entry{block.level, std::move(label), ChapterName(report_.chapters + 1) + "#" + id});
                    } else {
                        ++report_.tocEntriesOmitted;
                    }
                }
            }
            Write(block, id);
            ++report_.blocks;
            Budget(body_.size());
        }
        FinishChapter();
        report_.tocEntries = toc_.size();
    }
    void Write(const Block& block, const std::string& id) {
        if (block.kind == BlockKind::list_item) {
            if (quote_) CloseContainers();
            Item(block);
            return;
        }
        if (!lists_.empty() || (quote_ && block.kind != BlockKind::block_quote)) CloseContainers();
        switch (block.kind) {
        case BlockKind::heading: {
            const std::string tag = "h" + std::to_string(unsigned(block.level));
            body_ += "<" + tag;
            if (!id.empty()) body_ += " id=\"" + id + "\"";
            body_ += '>';
            Inline(block.runs);
            body_ += "</" + tag + ">\n";
            break;
        }
        case BlockKind::block_quote:
            if (!quote_) body_ += "<blockquote>\n";
            quote_ = true;
            [[fallthrough]];
        case BlockKind::paragraph:
            body_ += "<p>";
            Inline(block.runs);
            body_ += "</p>\n";
            break;
        case BlockKind::thematic_break: body_ += "<hr/>\n"; break;
        case BlockKind::code_block: Code(block); break;
        case BlockKind::table: Table(block); break;
        case BlockKind::list_item: break;
        }
    }
    void Item(const Block& block) {
        const std::size_t depth = std::size_t(block.level) + 1;
        while (lists_.size() > depth) CloseList();
        if (lists_.size() == depth) {
            if (lists_.back().ordered != block.ordered) {
                CloseList();
            } else if (lists_.back().itemOpen) {
                body_ += "</li>\n";
                lists_.back().itemOpen = false;
            }
        }
        while (lists_.size() < depth) {
            if (!lists_.empty() && !lists_.back().itemOpen) {
                body_ += "<li class=\"gap\">";
                lists_.back().itemOpen = true;
                ++report_.listLevelGaps;
            }
            const bool ordered = lists_.size() + 1 == depth && block.ordered;
            body_ += ordered ? "\n<ol>\n" : "\n<ul>\n";
            lists_.push_back(List{ordered, false});
        }
        body_ += "<li>";
        lists_.back().itemOpen = true;
        Inline(block.runs);
    }
    void Code(const Block& block) {
        body_ += "<pre><code";
        if (!block.language.empty()) {
            const bool token = block.language.size() <= 256 && std::none_of(block.language.begin(), block.language.end(), Space)
                && kit::EscapeXmlAttribute(block.language);
            if (token) {
                body_ += " class=\"language-";
                EscapedValue(body_, block.language);
                body_ += '"';
            } else {
                ++report_.codeLanguagesDropped;
            }
        }
        body_ += '>';
        const auto start = body_.size();
        char previous = 0;
        for (const auto& run : block.runs) {
            Text(run.text, previous, "\n");
            Budget(body_.size());
        }
        // Some readers drop a newline right after the start tag, as HTML parsers do.
        if (body_.size() > start && body_[start] == '\n') body_.insert(start, "<span></span>");
        body_ += "</code></pre>\n";
    }
    void Table(const Block& block) {
        body_ += "<table>\n";
        bool header = options_.tableHeader;
        if (!header) body_ += "<tbody>\n";
        bool body = !header;
        for (const auto& row : block.rows) {
            if (header && row.empty()) continue;
            if (!body && !header) { body_ += "<tbody>\n"; body = true; }
            body_ += header ? "<thead>\n<tr>" : "<tr>";
            for (const auto& cell : row) {
                body_ += header ? "<th scope=\"col\">" : "<td>";
                Inline(cell);
                body_ += header ? "</th>" : "</td>";
                Budget(body_.size());
            }
            body_ += header ? "</tr>\n</thead>\n" : "</tr>\n";
            header = false;
        }
        if (body) body_ += "</tbody>\n";
        body_ += "</table>\n";
    }
    // Appends text with each LF, CR LF or CR as `lineBreak`; `previous` spans run boundaries.
    void Text(std::string_view text, char& previous, std::string_view lineBreak) {
        std::size_t start = 0;
        for (std::size_t i = 0; i < text.size(); ++i) {
            const char c = text[i];
            if (c == '\n' || c == '\r') {
                report_.replacedCharacters += kit::AppendXmlText(body_, text.substr(start, i - start));
                start = i + 1;
                if (c == '\r') ++report_.carriageReturnsNormalized;
                if (!(c == '\n' && previous == '\r')) body_ += lineBreak;
            }
            previous = c;
        }
        report_.replacedCharacters += kit::AppendXmlText(body_, text.substr(start));
    }
    // XHTML collapses tabs, runs of spaces and spaces at a line start: such text needs pre-wrap.
    static bool SignificantSpace(const Runs& runs) {
        bool blank = true;
        for (const auto& run : runs)
            for (const char c : run.text) {
                if (c == '\t' || (c == ' ' && blank)) return true;
                blank = c == ' ' || c == '\n' || c == '\r';
            }
        return false;
    }
    void Inline(const Runs& runs) {
        if (!HasText(runs)) {
            for (std::size_t i = 0; i < runs.size(); ++i)
                if (!runs[i].link.empty() && (i == 0 || runs[i].link != runs[i - 1].link)) ++report_.linksDropped;
            return;
        }
        const bool preserve = SignificantSpace(runs);
        if (preserve) { body_ += "<span class=\"ws\">"; ++report_.preservedWhitespace; }
        char previous = 0;
        for (std::size_t i = 0; i < runs.size();) {
            // Neighbouring runs with one target are one link.
            const auto& target = runs[i].link;
            auto end = i;
            bool any = false;
            while (end < runs.size() && runs[end].link == target) any = !runs[end++].text.empty() || any;
            if (!any) { // A link without text has nothing to show.
                if (!target.empty()) ++report_.linksDropped;
                i = end;
                continue;
            }
            std::optional<std::string> url;
            if (!target.empty()) {
                url = UrlFor(target);
                if (!url) {
                    ++report_.linksDropped;
                } else {
                    ++report_.links;
                    if (*url != target) ++report_.linksEscaped;
                    body_ += "<a href=\"";
                    EscapedValue(body_, *url);
                    body_ += "\">";
                }
            }
            for (; i < end; ++i) {
                const auto& run = runs[i];
                if (run.text.empty()) continue;
                if (run.bold) body_ += "<strong>";
                if (run.italic) body_ += "<em>";
                Text(run.text, previous, "<br/>");
                if (run.italic) body_ += "</em>";
                if (run.bold) body_ += "</strong>";
                Budget(body_.size());
            }
            if (url) body_ += "</a>";
        }
        if (preserve) body_ += "</span>";
    }

    // ---- Navigation ----
    // Calls open(entry), then nest(true)/nest(false) around children, then close(). Skipped
    // heading levels nest directly under the nearest shallower heading.
    template <class Open, class Nest, class Close> std::size_t Tree(Open&& open, Nest&& nest, Close&& close) const {
        std::vector<std::uint32_t> levels;
        std::size_t deepest = 0;
        for (const auto& entry : toc_) {
            bool child = !levels.empty();
            while (!levels.empty() && levels.back() >= entry.level) {
                if (!child) nest(false);
                close();
                levels.pop_back();
                child = false;
            }
            if (child) nest(true);
            open(entry);
            levels.push_back(entry.level);
            deepest = std::max(deepest, levels.size());
        }
        for (bool leaf = true; !levels.empty(); leaf = false) {
            if (!leaf) nest(false);
            close();
            levels.pop_back();
        }
        return deepest;
    }
    void Navigation() {
        std::string out;
        Document(out, title_, "style.css");
        out += "<body>\n<nav epub:type=\"toc\" role=\"doc-toc\" id=\"toc\">\n<h1>";
        Escaped(out, title_);
        out += "</h1>\n<ol>\n";
        (void)Tree(
            [&](const Entry& entry) {
                out += "<li><a href=\"" + entry.href + "\">";
                Escaped(out, entry.label);
                out += "</a>";
                Budget(out.size());
            },
            [&](bool begin) { out += begin ? "\n<ol>\n" : "</ol>\n"; },
            [&] { out += "</li>\n"; });
        out += "</ol>\n</nav>\n</body>\n</html>\n";
        Member("EPUB/nav.xhtml", out);
    }
    void Ncx() {
        std::string points;
        std::size_t order = 0;
        const auto depth = Tree(
            [&](const Entry& entry) {
                const auto number = std::to_string(++order);
                points += "<navPoint id=\"n" + number + "\" playOrder=\"" + number + "\"><navLabel><text>";
                Escaped(points, entry.label);
                points += "</text></navLabel><content src=\"" + entry.href + "\"/>";
                Budget(points.size());
            },
            [&](bool begin) { if (begin) points += '\n'; },
            [&] { points += "</navPoint>\n"; });
        std::string out(xmlDeclaration);
        out += "<ncx xmlns=\"http://www.daisy.org/z3986/2005/ncx/\" version=\"2005-1\" xml:lang=\"";
        EscapedValue(out, options_.language);
        out += "\">\n<head>\n<meta name=\"dtb:uid\" content=\"";
        EscapedValue(out, identifier_);
        out += "\"/>\n<meta name=\"dtb:depth\" content=\"" + std::to_string(depth)
            + "\"/>\n<meta name=\"dtb:totalPageCount\" content=\"0\"/>\n<meta name=\"dtb:maxPageNumber\" content=\"0\"/>\n</head>\n<docTitle><text>";
        Escaped(out, title_);
        out += "</text></docTitle>\n";
        if (!options_.author.empty()) {
            out += "<docAuthor><text>";
            Escaped(out, options_.author);
            out += "</text></docAuthor>\n";
        }
        out += "<navMap>\n";
        out += points;
        out += "</navMap>\n</ncx>\n";
        Member("EPUB/toc.ncx", out);
    }
    void Package() {
        std::string out(xmlDeclaration);
        out += "<package xmlns=\"http://www.idpf.org/2007/opf\" version=\"3.0\" unique-identifier=\"pub-id\" xml:lang=\"";
        EscapedValue(out, options_.language);
        out += rtl_ ? "\" dir=\"rtl\">\n" : "\">\n";
        out += "<metadata xmlns:dc=\"http://purl.org/dc/elements/1.1/\">\n<dc:identifier id=\"pub-id\">";
        Escaped(out, identifier_);
        out += "</dc:identifier>\n<dc:title>";
        Escaped(out, title_);
        out += "</dc:title>\n<dc:language>";
        Escaped(out, options_.language);
        out += "</dc:language>\n";
        if (!options_.author.empty()) {
            out += "<dc:creator id=\"creator\">";
            Escaped(out, options_.author);
            out += "</dc:creator>\n<meta refines=\"#creator\" property=\"role\" scheme=\"marc:relators\">aut</meta>\n";
        }
        out += "<meta property=\"dcterms:modified\">" + options_.modified + "</meta>\n"
               "<meta property=\"schema:accessMode\">textual</meta>\n"
               "<meta property=\"schema:accessModeSufficient\">textual</meta>\n"
               "<meta property=\"schema:accessibilityFeature\">tableOfContents</meta>\n"
               "<meta property=\"schema:accessibilityFeature\">structuralNavigation</meta>\n"
               "<meta property=\"schema:accessibilityHazard\">none</meta>\n"
               "</metadata>\n<manifest>\n"
               "<item id=\"nav\" href=\"nav.xhtml\" media-type=\"application/xhtml+xml\" properties=\"nav\"/>\n"
               "<item id=\"ncx\" href=\"toc.ncx\" media-type=\"application/x-dtbncx+xml\"/>\n"
               "<item id=\"css\" href=\"style.css\" media-type=\"text/css\"/>\n";
        for (std::size_t i = 1; i <= report_.chapters; ++i)
            out += "<item id=\"c" + std::to_string(i) + "\" href=\"" + ChapterName(i) + "\" media-type=\"application/xhtml+xml\"/>\n";
        out += "</manifest>\n<spine toc=\"ncx\"";
        out += rtl_ ? " page-progression-direction=\"rtl\">\n" : ">\n";
        for (std::size_t i = 1; i <= report_.chapters; ++i) out += "<itemref idref=\"c" + std::to_string(i) + "\"/>\n";
        out += "</spine>\n</package>\n";
        Member("EPUB/package.opf", out);
    }

    const document::Document& model_;
    const Options& options_;
    const Limits& limits_;
    Report& report_;
    kit::ZipWriter zip_;
    std::uint64_t expanded_ = 0, stride_ = 1;
    std::uint32_t tocLevel_ = 3, topLevel_ = 1;
    bool headless_ = false, rtl_ = false, quote_ = false;
    std::string title_, identifier_, body_, chapterTitle_;
    std::vector<List> lists_;
    std::vector<Entry> toc_;
};
} // namespace

Result Write(const document::Document& model, const Options& options, const Limits& limits) noexcept {
    Result result;
    try {
        if (!options.title.empty()) CheckText(options.title, 1024, "title");
        if (!options.author.empty()) CheckText(options.author, 1024, "author");
        if (!options.identifier.empty()) CheckText(options.identifier, 256, "identifier");
        if (std::any_of(options.identifier.begin(), options.identifier.end(), Space)) Throw(Error::invalid_options, "identifier");
        if (!ValidLanguage(options.language)) Throw(Error::invalid_options, "language");
        if (!ValidTimestamp(options.modified)) Throw(Error::invalid_options, "modified");
        if (options.splitLevel < 1 || options.splitLevel > 3) Throw(Error::invalid_options, "split_level");
        if (options.tocDepth < 1 || options.tocDepth > 6) Throw(Error::invalid_options, "toc_depth");
        if (limits.maximumChapters == 0) Throw(Error::invalid_options, "maximum_chapters");
        Book book(model, options, limits, result.report);
        result.bytes = book.Run();
        return result;
    } catch (const Fail& fail) {
        result.error = fail.error;
        try { result.option = fail.option; } catch (...) { result.option.clear(); }
    } catch (const std::bad_alloc&) {
        result.error = Error::allocation_failed;
    } catch (...) {
        result.error = Error::internal;
    }
    result.bytes.clear();
    return result;
}
std::string_view ErrorCode(Error error) noexcept {
    switch (error) {
    case Error::none: return "none";
    case Error::invalid_options: return "invalid_options";
    case Error::invalid_document: return "invalid_document";
    case Error::empty_document: return "empty_document";
    case Error::block_limit: return "block_limit";
    case Error::expanded_limit: return "expanded_limit";
    case Error::output_limit: return "output_limit";
    case Error::allocation_failed: return "allocation_failed";
    case Error::internal: return "internal_failure";
    }
    return "internal_failure";
}
std::string_view ErrorMessage(Error error) noexcept {
    switch (error) {
    case Error::none: return "The book was written.";
    case Error::invalid_options: return "An EPUB option is invalid.";
    case Error::invalid_document: return "The document holds a block, heading level or list level outside the document model.";
    case Error::empty_document: return "The document has no text to put in a book.";
    case Error::block_limit: return "The document has more blocks than this conversion admits.";
    case Error::expanded_limit: return "The uncompressed book is larger than this conversion admits.";
    case Error::output_limit: return "The EPUB file is larger than this conversion admits.";
    case Error::allocation_failed: return "Writing the book ran out of memory.";
    case Error::internal: return "Writing the book failed unexpectedly.";
    }
    return "Writing the book failed unexpectedly.";
}
} // namespace arken::fmt::epubw
