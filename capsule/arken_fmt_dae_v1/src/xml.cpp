#include "xml.hpp"
#include <algorithm>

namespace arken::fmt::dae::xml {
namespace {
[[noreturn]] void Truncated() { Reject("truncated", "The XML document ends before its last element is closed."); }
[[noreturn]] void Syntax(const char* message) { Reject("invalid_syntax", message); }

void AppendUtf8(std::string& out, std::uint32_t c) {
    if (c < 0x80) {
        out += static_cast<char>(c);
    } else if (c < 0x800) {
        out += static_cast<char>(0xc0 | (c >> 6));
        out += static_cast<char>(0x80 | (c & 0x3f));
    } else if (c < 0x10000) {
        out += static_cast<char>(0xe0 | (c >> 12));
        out += static_cast<char>(0x80 | ((c >> 6) & 0x3f));
        out += static_cast<char>(0x80 | (c & 0x3f));
    } else {
        out += static_cast<char>(0xf0 | (c >> 18));
        out += static_cast<char>(0x80 | ((c >> 12) & 0x3f));
        out += static_cast<char>(0x80 | ((c >> 6) & 0x3f));
        out += static_cast<char>(0x80 | (c & 0x3f));
    }
}
bool NameEnd(char c) noexcept {
    return IsSpace(c) || c == '/' || c == '>' || c == '=' || c == '<' || c == '&' || c == '"' || c == '\'' || c == '?' || c == '!';
}
bool SameIgnoringCase(std::string_view a, std::string_view lower) noexcept {
    return a.size() == lower.size() && std::equal(a.begin(), a.end(), lower.begin(), [](char x, char y) {
        return (x >= 'A' && x <= 'Z' ? static_cast<char>(x - 'A' + 'a') : x) == y;
    });
}
// The reference that starts at text[at] == '&'. Moves `at` behind it.
void Resolve(std::string_view text, std::size_t& at, std::string* out) {
    const auto end = text.substr(at, 16).find(';');
    if (end == std::string_view::npos) Syntax("An XML character reference is not terminated.");
    auto body = text.substr(at + 1, end - 1);
    at += end + 1;
    std::uint32_t code = 0;
    if (body == "lt") code = '<';
    else if (body == "gt") code = '>';
    else if (body == "amp") code = '&';
    else if (body == "quot") code = '"';
    else if (body == "apos") code = '\'';
    else if (body.starts_with('#')) {
        body.remove_prefix(1);
        const int base = body.starts_with('x') ? 16 : 10;
        if (base == 16) body.remove_prefix(1);
        const auto parsed = std::from_chars(body.data(), body.data() + body.size(), code, base);
        if (body.empty() || parsed.ec != std::errc{} || parsed.ptr != body.data() + body.size()) code = 0;
        if (code == 0 || code > 0x10ffff || (code >= 0xd800 && code < 0xe000)) Syntax("An XML character reference is not valid.");
    } else {
        Syntax("The XML document uses an entity that is not predefined.");
    }
    if (out) AppendUtf8(*out, code);
}
void ResolveAll(std::string_view text, std::string* out) {
    for (std::size_t at = 0; at < text.size();) {
        const auto next = std::min(text.find('&', at), text.size());
        if (out) out->append(text.substr(at, next - at));
        at = next;
        if (at < text.size()) Resolve(text, at, out);
    }
}
} // namespace

std::string_view Trim(std::string_view s) noexcept {
    while (!s.empty() && IsSpace(s.front())) s.remove_prefix(1);
    while (!s.empty() && IsSpace(s.back())) s.remove_suffix(1);
    return s;
}

Document::Document(std::span<const std::byte> source, std::uint64_t maximumElements, std::uint32_t maximumDepth) {
    decode(source);
    if (text_.size() >= none) Reject("source_limit", "The source file is too large for this reader.");
    if (const auto start = Trim(text_); !start.empty() && start.front() != '<') Reject("wrong_magic", "The file is not an XML document.");
    if (text_.find('\0') != std::string_view::npos) Syntax("The XML document contains a NUL character.");
    parse(std::min<std::uint64_t>(maximumElements, none / 8), maximumDepth);
}

void Document::decode(std::span<const std::byte> source) {
    const auto byte = [&](std::size_t i) { return std::to_integer<std::uint32_t>(source[i]); };
    text_ = {reinterpret_cast<const char*>(source.data()), source.size()};
    int wide = 0; // 1 little-endian, 2 big-endian UTF-16
    if (text_.starts_with("\xff\xfe") || (source.size() >= 4 && text_[0] == '<' && text_[1] == '\0' && text_[2] != '\0')) wide = 1;
    if (text_.starts_with("\xfe\xff") || (source.size() >= 4 && text_[0] == '\0' && text_[1] == '<' && text_[2] == '\0')) wide = 2;
    if (wide) {
        if (source.size() % 2) Reject("truncated", "The UTF-16 text ends inside a character.");
        const auto unit = [&](std::size_t i) { return wide == 1 ? byte(i) | (byte(i + 1) << 8) : (byte(i) << 8) | byte(i + 1); };
        owned_.reserve(source.size() / 2);
        for (std::size_t i = 0; i < source.size(); i += 2) {
            std::uint32_t c = unit(i);
            if (i == 0 && c == 0xfeff) continue;
            if (c >= 0xd800 && c < 0xe000) {
                const std::uint32_t low = c < 0xdc00 && i + 2 < source.size() ? unit(i + 2) : 0;
                if (low < 0xdc00 || low > 0xdfff) Syntax("The UTF-16 text has an unpaired surrogate.");
                c = 0x10000 + ((c - 0xd800) << 10) + (low - 0xdc00);
                i += 2;
            }
            AppendUtf8(owned_, c);
        }
        text_ = owned_;
        return;
    }
    if (text_.starts_with("\xef\xbb\xbf")) {
        text_.remove_prefix(3);
        return;
    }
    // The encoding named in the XML declaration.
    if (!text_.starts_with("<?xml")) return;
    const auto declaration = text_.substr(0, std::min(text_.find("?>"), std::size_t{512}));
    const auto at = declaration.find("encoding");
    if (at == std::string_view::npos) return;
    const auto open = declaration.find_first_of("\"'", at);
    if (open == std::string_view::npos) return;
    const auto close = declaration.find(declaration[open], open + 1);
    if (close == std::string_view::npos) return;
    const auto encoding = declaration.substr(open + 1, close - open - 1);
    if (SameIgnoringCase(encoding, "utf-8") || SameIgnoringCase(encoding, "utf8")) return;
    if (std::none_of(text_.begin(), text_.end(), [](char c) { return static_cast<unsigned char>(c) >= 0x80; })) return;
    if (!SameIgnoringCase(encoding, "iso-8859-1") && !SameIgnoringCase(encoding, "latin1") && !SameIgnoringCase(encoding, "windows-1252")
        && !SameIgnoringCase(encoding, "us-ascii") && !SameIgnoringCase(encoding, "ascii"))
        Reject("unsupported_variant", "The XML document uses an encoding other than UTF-8, UTF-16 and ISO-8859-1.");
    owned_.reserve(text_.size() + text_.size() / 8);
    for (const char c : text_) AppendUtf8(owned_, static_cast<unsigned char>(c));
    text_ = owned_;
}

std::uint32_t Document::nameEnd(std::uint32_t at) const {
    const auto begin = at;
    while (at < text_.size() && !NameEnd(text_[at])) ++at;
    if (at == text_.size()) Truncated();
    const char first = text_[begin];
    if (at == begin || first == '-' || first == '.' || (first >= '0' && first <= '9')) Syntax("An XML name is missing or malformed.");
    return at;
}

void Document::addText(std::uint32_t element, Range range, bool literal) {
    auto& e = elements_[element];
    const auto s = view(range);
    // White space matters only between two pieces of text (a comment may separate them).
    if (s.empty() || (e.firstText == none && !literal && Trim(s).empty())) return;
    if (!literal) ResolveAll(s, nullptr);
    const auto index = static_cast<std::uint32_t>(texts_.size());
    texts_.push_back({range, none, literal});
    if (e.firstText == none) e.firstText = index;
    else texts_[e.lastText].next = index;
    e.lastText = index;
}

void Document::parse(std::uint64_t maximumElements, std::uint32_t maximumDepth) {
    const auto size = static_cast<std::uint32_t>(text_.size());
    std::uint32_t at = 0, current = none, depth = 0;
    const auto skipSpace = [&] {
        while (at < size && IsSpace(text_[at])) ++at;
        if (at == size) Truncated();
    };
    const auto after = [&](std::string_view terminator, std::uint32_t from) {
        const auto found = text_.find(terminator, from);
        if (found == std::string_view::npos) Truncated();
        return static_cast<std::uint32_t>(found);
    };
    while (at < size) {
        if (text_[at] != '<') {
            const auto end = static_cast<std::uint32_t>(std::min<std::size_t>(text_.find('<', at), size));
            if (current != none) {
                if (end == size) Truncated();
                addText(current, {at, end}, false);
            } else if (!Trim(text_.substr(at, end - at)).empty()) {
                Syntax("The XML document has text outside its root element.");
            }
            at = end;
            continue;
        }
        const auto rest = text_.substr(at);
        if (rest.starts_with("<!--")) {
            at = after("-->", at + 4) + 3;
        } else if (rest.starts_with("<?")) {
            at = after("?>", at + 2) + 2;
        } else if (rest.starts_with("<![CDATA[")) {
            if (current == none) Syntax("The XML document has text outside its root element.");
            const auto end = after("]]>", at + 9);
            addText(current, {at + 9, end}, true);
            at = end + 3;
        } else if (rest.starts_with("<!DOCTYPE")) {
            Reject("unsupported_variant", "XML documents with a document type declaration are not read.");
        } else if (rest.starts_with("<!")) {
            if (std::string_view("<!DOCTYPE").starts_with(rest) || std::string_view("<![CDATA[").starts_with(rest)) Truncated();
            Syntax("The XML document has an unknown declaration.");
        } else if (rest.starts_with("</")) {
            const auto end = nameEnd(at + 2);
            if (current == none || view({at + 2, end}) != view(elements_[current].qname))
                Syntax("An XML end tag does not match the open element.");
            at = end;
            skipSpace();
            if (text_[at] != '>') Syntax("An XML end tag is malformed.");
            ++at;
            current = elements_[current].parent;
            --depth;
        } else {
            if (at + 1 == size) Truncated();
            if (current == none && !elements_.empty()) Syntax("The XML document has more than one root element.");
            if (elements_.size() >= maximumElements) Reject("limit_exceeded", "The document has more XML elements than this conversion admits.");
            if (depth >= maximumDepth) Reject("limit_exceeded", "The XML elements are nested too deeply.");
            Element element;
            element.qname = {at + 1, nameEnd(at + 1)};
            const auto colon = view(element.qname).rfind(':');
            element.local = element.qname.begin + (colon == std::string_view::npos ? 0 : static_cast<std::uint32_t>(colon) + 1);
            element.parent = current;
            element.firstAttribute = static_cast<std::uint32_t>(attributes_.size());
            at = element.qname.end;
            bool closed = false;
            for (;;) {
                const auto before = at;
                skipSpace();
                if (text_[at] == '>') {
                    ++at;
                    break;
                }
                if (text_[at] == '/') {
                    if (at + 1 == size) Truncated();
                    if (text_[at + 1] != '>') Syntax("An XML start tag is malformed.");
                    at += 2;
                    closed = true;
                    break;
                }
                if (at == before) Syntax("An XML start tag is malformed.");
                Attribute attribute;
                attribute.name = {at, nameEnd(at)};
                at = attribute.name.end;
                skipSpace();
                if (text_[at] != '=') Syntax("An XML attribute has no value.");
                ++at;
                skipSpace();
                const char quote = text_[at];
                if (quote != '"' && quote != '\'') Syntax("An XML attribute value is not quoted.");
                attribute.value = {at + 1, after({&quote, 1}, at + 1)};
                at = attribute.value.end + 1;
                const auto value = view(attribute.value);
                if (value.find('<') != std::string_view::npos) Syntax("An XML attribute value contains '<'.");
                ResolveAll(value, nullptr);
                if (element.attributeCount >= 64 || attributes_.size() >= maximumElements * 4)
                    Reject("limit_exceeded", "The document has more XML attributes than this conversion admits.");
                for (auto i = element.firstAttribute; i < attributes_.size(); ++i)
                    if (view(attributes_[i].name) == view(attribute.name)) Syntax("An XML element repeats an attribute.");
                attributes_.push_back(attribute);
                ++element.attributeCount;
            }
            const auto index = static_cast<std::uint32_t>(elements_.size());
            if (current != none) {
                auto& parent = elements_[current];
                if (parent.firstChild == none) parent.firstChild = index;
                else elements_[parent.lastChild].next = index;
                parent.lastChild = index;
            }
            elements_.push_back(element);
            if (!closed) {
                current = index;
                ++depth;
            }
        }
    }
    if (current != none || elements_.empty()) Truncated();
}

std::optional<std::string> Document::attribute(std::uint32_t e, std::string_view name) const {
    const auto& element = elements_[e];
    spend(1 + element.attributeCount);
    for (std::uint32_t i = 0; i < element.attributeCount; ++i) {
        const auto& attribute = attributes_[element.firstAttribute + i];
        if (view(attribute.name) != name) continue;
        spend((attribute.value.end - attribute.value.begin) / 8);
        std::string value;
        ResolveAll(view(attribute.value), &value);
        return value;
    }
    return std::nullopt;
}

std::string_view Document::text(std::uint32_t e, std::string& storage) const {
    const auto first = elements_[e].firstText;
    if (first == none) return {};
    const auto& only = texts_[first];
    if (only.next == none && (only.literal || view(only.range).find('&') == std::string_view::npos)) return view(only.range);
    storage.clear();
    for (auto i = first; i != none; i = texts_[i].next) {
        if (texts_[i].literal) storage += view(texts_[i].range);
        else ResolveAll(view(texts_[i].range), &storage);
    }
    return storage;
}
} // namespace arken::fmt::dae::xml
