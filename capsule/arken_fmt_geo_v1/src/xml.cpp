#include "arken_fmt_geo_v1/geo_support.hpp"
#include <algorithm>

// Bounded XML 1.0 reader with namespaces. The tree is a flat pre-order array, so neither
// parsing nor walking recurses. A document type declaration is always a typed failure: there
// is no entity other than the five predefined ones, internal or external.
namespace arken::fmt::geo::detail {
namespace {
constexpr std::size_t maximumDepth = 200, maximumAttributes = 256, maximumBindings = 256;

[[noreturn]] void Bad(const char* message) { Fail("invalid_xml", message); }
[[noreturn]] void Truncated() { Fail("truncated", "The XML ends too early."); }

bool NameStart(char c) noexcept {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || static_cast<unsigned char>(c) >= 0x80;
}
bool NameChar(char c) noexcept { return NameStart(c) || (c >= '0' && c <= '9') || c == '-' || c == '.'; }
bool XmlCharacter(std::uint32_t c) noexcept {
    return c == 9 || c == 10 || c == 13 || (c >= 0x20 && c < 0xD800) || (c >= 0xE000 && c < 0xFFFE) || (c >= 0x10000 && c <= 0x10FFFF);
}

std::string Lower(std::string_view text) {
    std::string out(text);
    for (auto& c : out)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return out;
}
// Value of a pseudo-attribute of the XML declaration.
std::string_view Pseudo(std::string_view declaration, std::string_view name) {
    const auto found = declaration.find(name);
    if (found == std::string_view::npos) return {};
    auto rest = Trim(declaration.substr(found + name.size()));
    if (rest.empty() || rest.front() != '=') return {};
    rest = Trim(rest.substr(1));
    if (rest.empty() || (rest.front() != '"' && rest.front() != '\'')) return {};
    const auto close = rest.find(rest.front(), 1);
    return close == std::string_view::npos ? std::string_view{} : rest.substr(1, close - 1);
}

std::string FromUtf16(registry::Bytes bytes, bool bigEndian) {
    if (bytes.size() % 2) Truncated();
    std::string out;
    const auto unit = [&](std::size_t i) {
        const auto a = std::to_integer<std::uint32_t>(bytes[i]), b = std::to_integer<std::uint32_t>(bytes[i + 1]);
        return bigEndian ? (a << 8) | b : (b << 8) | a;
    };
    for (std::size_t i = 0; i < bytes.size(); i += 2) {
        auto c = unit(i);
        if (c >= 0xD800 && c < 0xE000) {
            const auto low = c < 0xDC00 && i + 3 < bytes.size() ? unit(i + 2) : 0;
            if (low < 0xDC00 || low > 0xDFFF) Fail("invalid_text", "The UTF-16 text holds an unpaired surrogate.");
            c = 0x10000 + ((c - 0xD800) << 10) + (low - 0xDC00);
            i += 2;
        }
        AppendUtf8(out, c);
    }
    return out;
}
std::string FromSingleByte(std::string_view text, bool windows) {
    static constexpr std::uint16_t high[32] = {0x20AC, 0, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160,
        0x2039, 0x0152, 0, 0x017D, 0, 0, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A,
        0x0153, 0, 0x017E, 0x0178};
    std::string out;
    for (const char c : text) {
        std::uint32_t code = static_cast<unsigned char>(c);
        if (windows && code >= 0x80 && code < 0xA0) {
            code = high[code - 0x80];
            if (!code) Fail("invalid_text", "The text holds a byte that its declared encoding does not define.");
        }
        AppendUtf8(out, code);
    }
    return out;
}
std::string ToUtf8(registry::Bytes bytes, Counts& counts) {
    const std::string_view raw(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    std::string text;
    bool converted = false;
    if (raw.starts_with("\xFF\xFE") || raw.starts_with("\xFE\xFF")) {
        text = FromUtf16(bytes.subspan(2), raw.front() == '\xFE');
        converted = true;
    } else {
        text = raw.starts_with("\xEF\xBB\xBF") ? raw.substr(3) : raw;
    }
    if (raw.starts_with("PK\x03\x04")) Fail("archive_input", "The file is a ZIP archive (KMZ). Extract the KML inside it first.");
    if (text.starts_with("<?xml") && text.size() > 5 && IsSpace(text[5])) {
        const auto close = text.find("?>");
        if (close == std::string::npos) Truncated();
        const auto declaration = std::string_view(text).substr(5, close - 5);
        if (Pseudo(declaration, "version") != "1.0") Fail("unsupported_xml_version", "Only XML 1.0 is supported.");
        const auto encoding = Lower(Pseudo(declaration, "encoding"));
        if (!converted && !encoding.empty() && encoding != "utf-8" && encoding != "utf8") {
            const bool windows = encoding == "windows-1252" || encoding == "cp1252";
            const bool ascii = encoding == "us-ascii" || encoding == "ascii";
            if (!windows && !ascii && encoding != "iso-8859-1" && encoding != "latin1" && encoding != "iso8859-1")
                Fail("unsupported_encoding", "The XML declares a character encoding other than UTF-8, UTF-16, US-ASCII, ISO-8859-1 or Windows-1252.");
            if (!ascii) {
                text = FromSingleByte(text, windows);
                counts.add("text_transcoded");
            }
        }
    }
    if (converted) counts.add("text_transcoded");
    if (!ValidUtf8(text)) Fail("invalid_text", "The text does not match its character encoding.");
    return text;
}

class Reader {
public:
    Reader(XmlDocument& document, const registry::Limits& limits, Counts& counts)
        : doc_(document), text_(document.source), counts_(counts),
          maximumNodes_(std::min<std::uint64_t>(limits.maximumItems, 0xfffffff0u)), maximumBytes_(limits.maximumModelBytes) {}

    void run() {
        prolog();
        while (at_ < text_.size()) {
            if (text_[at_] != '<') {
                characterData();
            } else if (starts("<!--")) {
                comment();
            } else if (starts("<![CDATA[")) {
                cdata();
            } else if (starts("<?")) {
                instruction();
            } else if (starts("</")) {
                endTag();
            } else if (starts("<!")) {
                if (std::string_view("<!--").starts_with(text_.substr(at_, 4)) || std::string_view("<![CDATA[").starts_with(text_.substr(at_, 9)))
                    Truncated();
                if (starts("<!DOCTYPE")) Fail("doctype_forbidden", "The XML holds a document type declaration, which is never processed.");
                Bad("The XML holds an unexpected declaration.");
            } else {
                startTag();
            }
        }
        if (!open_.empty() || doc_.nodes.empty()) Truncated();
    }

private:
    struct Open {
        std::uint32_t node;
        std::string_view qualified;
        std::size_t bindings;
        bool children = false;
    };
    struct Binding {
        std::string_view prefix;
        std::size_t at, size;
    };

    [[nodiscard]] bool starts(std::string_view expected) const { return text_.substr(at_, expected.size()) == expected; }
    void space() {
        while (at_ < text_.size() && IsSpace(text_[at_])) ++at_;
    }
    char peek() const {
        if (at_ >= text_.size()) Truncated();
        return text_[at_];
    }
    void prolog() {
        if (starts("<?xml") && at_ + 5 < text_.size() && IsSpace(text_[at_ + 5])) at_ = text_.find("?>") + 2; // checked by ToUtf8
    }
    void comment() {
        const auto close = text_.find("--", at_ + 4);
        if (close == std::string_view::npos || close + 2 >= text_.size()) Truncated();
        if (text_[close + 2] != '>') Bad("An XML comment holds two hyphens in a row.");
        checkCharacters(text_.substr(at_, close - at_));
        at_ = close + 3;
    }
    void instruction() {
        const auto close = text_.find("?>", at_ + 2);
        if (close == std::string_view::npos) Truncated();
        const auto body = text_.substr(at_ + 2, close - at_ - 2);
        if (body.empty() || !NameStart(body.front())) Bad("The XML holds a malformed processing instruction.");
        const auto target = Lower(body.substr(0, std::min(body.find_first_of(" \t\r\n"), body.size())));
        if (target == "xml") Bad("The XML declaration is not at the start of the file.");
        checkCharacters(body);
        at_ = close + 2;
    }
    void checkCharacters(std::string_view raw) const {
        for (std::size_t i = 0; i < raw.size(); ++i) {
            const auto c = static_cast<unsigned char>(raw[i]);
            if ((c < 0x20 && c != 9 && c != 10 && c != 13)
                || (c == 0xEF && static_cast<unsigned char>(raw[i + 1]) == 0xBF && static_cast<unsigned char>(raw[i + 2]) >= 0xBE))
                Fail("invalid_text", "The XML holds a character that XML forbids.");
        }
    }
    void charge(std::size_t bytes) {
        if (bytes > maximumBytes_ || doc_.arena.size() + pending_.size() > maximumBytes_ - bytes)
            Fail("limit_exceeded", "The XML text is larger than this conversion admits.");
    }
    // Appends raw text to `out` with line ends normalised and references resolved.
    void decode(std::string_view raw, std::string& out, bool attribute, bool references) {
        checkCharacters(raw);
        charge(raw.size());
        for (std::size_t i = 0; i < raw.size(); ++i) {
            const char c = raw[i];
            if (c == '\r') {
                if (i + 1 < raw.size() && raw[i + 1] == '\n') continue;
                out.push_back(attribute ? ' ' : '\n');
            } else if (attribute && (c == '\n' || c == '\t')) {
                out.push_back(' ');
            } else if (c != '&' || !references) {
                out.push_back(c);
            } else {
                const auto close = raw.substr(i, 16).find(';');
                if (close == std::string_view::npos) Bad("The XML holds an ampersand that does not start a reference.");
                reference(raw.substr(i + 1, close - 1), out);
                i += close;
            }
        }
    }
    static void reference(std::string_view name, std::string& out) {
        if (name == "amp") {
            out.push_back('&');
        } else if (name == "lt") {
            out.push_back('<');
        } else if (name == "gt") {
            out.push_back('>');
        } else if (name == "quot") {
            out.push_back('"');
        } else if (name == "apos") {
            out.push_back('\'');
        } else if (name.starts_with('#')) {
            const bool hex = name.starts_with("#x");
            const auto digits = name.substr(hex ? 2 : 1);
            std::uint32_t code = 0;
            const auto parsed = std::from_chars(digits.data(), digits.data() + digits.size(), code, hex ? 16 : 10);
            if (digits.empty() || parsed.ec != std::errc{} || parsed.ptr != digits.data() + digits.size() || !XmlCharacter(code))
                Bad("The XML holds an invalid character reference.");
            AppendUtf8(out, code);
        } else {
            Bad("The XML refers to an entity that is not predefined.");
        }
    }
    void characterData() {
        const auto next = std::min(text_.find('<', at_), text_.size());
        const auto raw = text_.substr(at_, next - at_);
        if (open_.empty()) {
            if (!Trim(raw).empty()) Bad(doc_.nodes.empty() ? "The file is not XML." : "Text follows the XML root element.");
        } else {
            if (raw.find("]]>") != std::string_view::npos) Bad("The XML text holds an unescaped ']]>'.");
            decode(raw, pending_, false, true);
        }
        at_ = next;
    }
    void cdata() {
        if (open_.empty()) Bad("The XML holds character data outside the root element.");
        const auto close = text_.find("]]>", at_ + 9);
        if (close == std::string_view::npos) Truncated();
        decode(text_.substr(at_ + 9, close - at_ - 9), pending_, false, false);
        at_ = close + 3;
    }
    std::uint32_t addNode() {
        if (doc_.nodes.size() >= maximumNodes_) Fail("limit_exceeded", "The XML holds more elements than this conversion admits.");
        doc_.nodes.emplace_back();
        return static_cast<std::uint32_t>(doc_.nodes.size() - 1);
    }
    // White space between elements is layout; white space that is an element's whole content is kept.
    void flush(bool closing) {
        if (pending_.empty()) return;
        if (!open_.empty() && ((closing && !open_.back().children) || !Trim(pending_).empty())) {
            const auto node = addNode();
            doc_.nodes[node].textAt = doc_.arena.size();
            doc_.nodes[node].textSize = pending_.size();
            doc_.nodes[node].end = node + 1;
            doc_.arena += pending_;
        }
        pending_.clear();
    }
    std::string_view simpleName() {
        const auto start = at_;
        if (!NameStart(peek())) Bad("The XML holds a malformed name.");
        while (at_ < text_.size() && NameChar(text_[at_])) ++at_;
        return text_.substr(start, at_ - start);
    }
    std::pair<std::string_view, std::string_view> name() {
        auto first = simpleName();
        if (peek() != ':') return {{}, first};
        ++at_;
        return {first, simpleName()};
    }
    void startTag() {
        flush(false);
        if (open_.empty() && !doc_.nodes.empty()) Bad("The XML holds more than one root element.");
        if (open_.size() >= maximumDepth) Fail("limit_exceeded", "The XML is nested more deeply than this conversion admits.");
        ++at_;
        const auto nameAt = at_;
        const auto [prefix, local] = name();
        const auto qualified = text_.substr(nameAt, at_ - nameAt);
        const auto node = addNode();
        const auto bindingsBefore = bindings_.size();
        const auto firstAttribute = doc_.attributes.size();
        bool empty = false;
        for (;;) {
            const auto before = at_;
            space();
            if (peek() == '>') {
                ++at_;
                break;
            }
            if (peek() == '/') {
                ++at_;
                if (peek() != '>') Bad("The XML holds a malformed tag.");
                ++at_;
                empty = true;
                break;
            }
            if (before == at_) Bad("The XML holds a malformed tag.");
            attribute(firstAttribute);
        }
        auto& added = doc_.nodes[node];
        added.prefix = prefix;
        added.name = local;
        added.firstAttribute = static_cast<std::uint32_t>(firstAttribute);
        added.attributes = static_cast<std::uint32_t>(doc_.attributes.size() - firstAttribute);
        bool found = false;
        for (std::size_t i = bindings_.size(); i-- > 0 && !found;)
            if (bindings_[i].prefix == prefix) {
                added.textAt = bindings_[i].at;
                added.textSize = bindings_[i].size;
                found = true;
            }
        if (!found && !prefix.empty()) {
            added.undeclared = true;
            counts_.add("undeclared_namespace_prefixes");
        }
        if (!open_.empty()) open_.back().children = true;
        if (empty) {
            added.end = node + 1;
            bindings_.resize(bindingsBefore);
        } else {
            open_.push_back(Open{node, qualified, bindingsBefore});
        }
    }
    void attribute(std::size_t firstAttribute) {
        const auto [prefix, local] = name();
        space();
        if (peek() != '=') Bad("An XML attribute has no value.");
        ++at_;
        space();
        const char quote = peek();
        if (quote != '"' && quote != '\'') Bad("An XML attribute value is not quoted.");
        const auto close = text_.find(quote, at_ + 1);
        if (close == std::string_view::npos) Truncated();
        const auto raw = text_.substr(at_ + 1, close - at_ - 1);
        if (raw.find('<') != std::string_view::npos) Bad("An XML attribute value holds an unescaped '<'.");
        if (doc_.attributes.size() - firstAttribute >= maximumAttributes)
            Fail("limit_exceeded", "An XML element has more attributes than this conversion admits.");
        if (doc_.attributes.size() >= maximumNodes_) Fail("limit_exceeded", "The XML holds more attributes than this conversion admits.");
        for (std::size_t i = firstAttribute; i < doc_.attributes.size(); ++i)
            if (doc_.attributes[i].prefix == prefix && doc_.attributes[i].name == local) Bad("An XML element repeats an attribute.");
        XmlAttribute added{prefix, local, doc_.arena.size(), 0};
        decode(raw, doc_.arena, true, true);
        added.valueSize = doc_.arena.size() - added.valueAt;
        at_ = close + 1;
        const bool plain = prefix.empty() && local == "xmlns";
        if (plain || prefix == "xmlns") {
            if (bindings_.size() >= maximumBindings) Fail("limit_exceeded", "The XML declares more namespaces than this conversion admits.");
            bindings_.push_back(Binding{plain ? std::string_view{} : local, added.valueAt, added.valueSize});
        }
        doc_.attributes.push_back(added);
    }
    void endTag() {
        if (open_.empty()) Bad("The XML holds an end tag without a start tag.");
        flush(true);
        at_ += 2;
        const auto start = at_;
        while (at_ < text_.size() && (NameChar(text_[at_]) || text_[at_] == ':')) ++at_;
        const auto qualified = text_.substr(start, at_ - start);
        space();
        if (peek() != '>' || qualified != open_.back().qualified) Bad("An XML end tag does not match its start tag.");
        ++at_;
        doc_.nodes[open_.back().node].end = static_cast<std::uint32_t>(doc_.nodes.size());
        bindings_.resize(open_.back().bindings);
        open_.pop_back();
    }

    XmlDocument& doc_;
    std::string_view text_;
    Counts& counts_;
    std::uint64_t maximumNodes_, maximumBytes_;
    std::size_t at_ = 0;
    std::string pending_;
    std::vector<Open> open_;
    std::vector<Binding> bindings_;
};
} // namespace

std::optional<std::string_view> XmlDocument::attribute(std::uint32_t node, std::string_view name) const {
    const auto& n = nodes[node];
    for (std::uint32_t i = n.firstAttribute; i < n.firstAttribute + n.attributes; ++i)
        if (attributes[i].prefix.empty() && attributes[i].name == name) return slice(attributes[i].valueAt, attributes[i].valueSize);
    return std::nullopt;
}
std::string XmlDocument::text(std::uint32_t node) const {
    std::string out;
    for (auto i = node + 1; i < nodes[node].end; ++i)
        if (nodes[i].isText()) out += slice(nodes[i].textAt, nodes[i].textSize);
    return out;
}
bool XmlDocument::hasElements(std::uint32_t node) const {
    for (auto i = node + 1; i < nodes[node].end; ++i)
        if (!nodes[i].isText()) return true;
    return false;
}

std::unique_ptr<XmlDocument> ParseXml(registry::Bytes bytes, const registry::Limits& limits, Counts& counts) {
    auto document = std::make_unique<XmlDocument>(); // stable address: names point into `source`
    document->source = ToUtf8(bytes, counts);
    Reader(*document, limits, counts).run();
    return document;
}

void PutEscaped(Output& out, std::string_view text, Counts& counts, bool attribute) {
    std::size_t plain = 0;
    const auto replace = [&](std::size_t at, std::size_t size, std::string_view with) {
        out.put(text.substr(plain, at - plain));
        out.put(with);
        plain = at + size;
    };
    for (std::size_t i = 0; i < text.size(); ++i) {
        const auto c = static_cast<unsigned char>(text[i]);
        if (c == '&') {
            replace(i, 1, "&amp;");
        } else if (c == '<') {
            replace(i, 1, "&lt;");
        } else if (c == '>') {
            replace(i, 1, "&gt;");
        } else if (c == '\r') {
            replace(i, 1, "&#13;");
        } else if (attribute && c == '"') {
            replace(i, 1, "&quot;");
        } else if (attribute && c == '\n') {
            replace(i, 1, "&#10;");
        } else if (attribute && c == '\t') {
            replace(i, 1, "&#9;");
        } else if (c < 0x20 && c != '\n' && c != '\t') {
            replace(i, 1, "\xEF\xBF\xBD");
            counts.add("invalid_xml_characters_replaced");
        } else if (c == 0xEF && i + 2 < text.size() && static_cast<unsigned char>(text[i + 1]) == 0xBF
                   && static_cast<unsigned char>(text[i + 2]) >= 0xBE) {
            replace(i, 3, "\xEF\xBF\xBD");
            counts.add("invalid_xml_characters_replaced");
            i += 2;
        }
    }
    out.put(text.substr(plain));
}
void PutElement(Output& out, std::string_view name, std::string_view text, Counts& counts) {
    out.put('<');
    out.put(name);
    out.put('>');
    PutEscaped(out, text, counts);
    out.put("</");
    out.put(name);
    out.put('>');
}
} // namespace arken::fmt::geo::detail
