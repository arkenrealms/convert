#include "detail.hpp"
#include <algorithm>

namespace arken::fmt::xps::detail {
namespace {
bool XmlChar(char32_t c) {
    return c == 0x9 || c == 0xa || c == 0xd || (c >= 0x20 && c <= 0xd7ff) || (c >= 0xe000 && c <= 0xfffd) || (c >= 0x10000 && c <= 0x10ffff);
}
bool NameStart(unsigned char c) { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_' || c == ':' || c >= 0x80; }
bool NameChar(unsigned char c) { return NameStart(c) || (c >= '0' && c <= '9') || c == '-' || c == '.'; }
struct Known { std::string_view uri; std::uint32_t ns; };
constexpr Known known[] = {
    {"http://schemas.microsoft.com/xps/2005/06", Ns::xps},
    {"http://schemas.openxps.org/oxps/v1.0", Ns::xps},
    {"http://schemas.openxmlformats.org/markup-compatibility/2006", Ns::compatibility},
    {"http://schemas.microsoft.com/xps/2005/06/resourcedictionary-key", Ns::key},
    {"http://schemas.openxps.org/oxps/v1.0/resourcedictionary-key", Ns::key},
    {"http://www.w3.org/XML/1998/namespace", Ns::xml},
    {"http://schemas.openxmlformats.org/package/2006/relationships", Ns::relationships}};

std::string FromUtf16(std::string_view in, bool big) {
    if (in.size() % 2) Fail(Error::xml_encoding);
    std::string out;
    out.reserve(in.size() / 2 + in.size() / 8);
    const auto unit = [&](std::size_t p) {
        const auto x = static_cast<unsigned char>(in[p]), y = static_cast<unsigned char>(in[p + 1]);
        return static_cast<char32_t>(big ? (x << 8) | y : (y << 8) | x);
    };
    for (std::size_t p = 0; p < in.size(); p += 2) {
        auto c = unit(p);
        if (c >= 0xd800 && c <= 0xdfff) {
            if (c >= 0xdc00 || p + 4 > in.size()) Fail(Error::xml_encoding);
            const auto low = unit(p + 2);
            if (low < 0xdc00 || low > 0xdfff) Fail(Error::xml_encoding);
            c = 0x10000 + ((c - 0xd800) << 10) + (low - 0xdc00);
            p += 2;
        }
        AppendUtf8(out, c);
    }
    return out;
}
}

std::size_t DecodeUtf8(std::string_view s, std::size_t at, char32_t& out) noexcept {
    if (at >= s.size()) return 0;
    const auto byte = [&](std::size_t i) { return static_cast<unsigned char>(s[i]); };
    const auto first = byte(at);
    if (first < 0x80) { out = first; return 1; }
    const std::size_t length = first >= 0xf0 && first <= 0xf4 ? 4 : first >= 0xe0 && first < 0xf0 ? 3 : first >= 0xc2 && first < 0xe0 ? 2 : 0;
    if (!length || s.size() - at < length) return 0;
    char32_t value = first & (0xffu >> (length + 1));
    for (std::size_t i = 1; i < length; ++i) {
        if ((byte(at + i) & 0xc0) != 0x80) return 0;
        value = (value << 6) | (byte(at + i) & 0x3fu);
    }
    if ((length == 3 && value < 0x800) || (length == 4 && (value < 0x10000 || value > 0x10ffff)) || (value >= 0xd800 && value <= 0xdfff)) return 0;
    out = value;
    return length;
}
void AppendUtf8(std::string& out, char32_t c) {
    const auto put = [&](char32_t v) { out.push_back(static_cast<char>(static_cast<unsigned char>(v))); };
    if (c < 0x80) put(c);
    else if (c < 0x800) { put(0xc0 | (c >> 6)); put(0x80 | (c & 0x3f)); }
    else if (c < 0x10000) { put(0xe0 | (c >> 12)); put(0x80 | ((c >> 6) & 0x3f)); put(0x80 | (c & 0x3f)); }
    else { put(0xf0 | (c >> 18)); put(0x80 | ((c >> 12) & 0x3f)); put(0x80 | ((c >> 6) & 0x3f)); put(0x80 | (c & 0x3f)); }
}

XmlReader::XmlReader(std::string bytes, const Limits& limits)
    : maximumDepth_(limits.maximumXmlDepth), maximumAttributes_(limits.maximumXmlAttributes) {
    const std::string_view in = bytes;
    bool wide = true;
    if (in.starts_with("\xfe\xff")) text_ = FromUtf16(in.substr(2), true);
    else if (in.starts_with("\xff\xfe")) text_ = FromUtf16(in.substr(2), false);
    else if (in.size() >= 2 && in[0] == '\0' && in[1] == '<') text_ = FromUtf16(in, true);
    else if (in.size() >= 2 && in[0] == '<' && in[1] == '\0') text_ = FromUtf16(in, false);
    else { text_ = std::move(bytes); wide = false; }
    if (std::string_view(text_).starts_with("\xef\xbb\xbf")) at_ = 3;
    char32_t c = 0;
    for (auto q = at_; q < text_.size();) {
        const auto n = DecodeUtf8(text_, q, c);
        if (!n) Fail(Error::xml_encoding);
        if (!XmlChar(c)) Fail(Error::xml_malformed);
        q += n;
    }
    bindings_.push_back({"xml", Ns::xml});
    bindings_.push_back({"", Ns::none});
    // XML declaration.
    if (starts("<?xml") && at_ + 5 < text_.size() && space(text_[at_ + 5])) {
        const auto end = text_.find("?>", at_);
        if (end == std::string::npos) Fail(Error::xml_malformed);
        const auto declaration = std::string_view(text_).substr(at_ + 5, end - at_ - 5);
        at_ = end + 2;
        const auto encoding = declaration.find("encoding");
        if (encoding != std::string_view::npos) {
            const auto open = declaration.find_first_of("\"'", encoding);
            const auto close = open == std::string_view::npos ? open : declaration.find(declaration[open], open + 1);
            if (close == std::string_view::npos) Fail(Error::xml_malformed);
            const auto value = Lowered(declaration.substr(open + 1, close - open - 1));
            const bool declaresWide = value == "utf-16" || value == "utf-16le" || value == "utf-16be" || value == "unicode";
            if (wide ? !declaresWide : value != "utf-8" && value != "utf8" && value != "us-ascii") Fail(Error::xml_encoding);
        }
    }
}

std::uint32_t XmlReader::intern(std::string uri) {
    if (uri.empty()) return Ns::none;
    for (const auto& k : known)
        if (uri == k.uri) return k.ns;
    const auto next = Ns::firstUnknown + static_cast<std::uint32_t>(interned_.size());
    return interned_.emplace(std::move(uri), next).first->second;
}
std::uint32_t XmlReader::resolve(std::string_view prefix) const {
    for (auto i = bindings_.size(); i-- > 0;)
        if (bindings_[i].prefix == prefix) return bindings_[i].ns;
    Fail(Error::xml_malformed);
}
std::string_view XmlReader::name() {
    const auto start = at_;
    if (at_ >= text_.size() || !NameStart(static_cast<unsigned char>(text_[at_]))) Fail(Error::xml_malformed);
    while (at_ < text_.size() && NameChar(static_cast<unsigned char>(text_[at_]))) ++at_;
    if (at_ - start > 1024) Fail(Error::xml_limit);
    return std::string_view(text_).substr(start, at_ - start);
}
// References decoded; literal white space becomes a space (attribute-value normalization).
std::string XmlReader::decode(std::string_view raw) {
    std::string out;
    out.reserve(raw.size());
    for (std::size_t i = 0; i < raw.size();) {
        const char c = raw[i];
        if (c == '<') Fail(Error::xml_malformed);
        if (c != '&') {
            if (c == '\r' && i + 1 < raw.size() && raw[i + 1] == '\n') ++i;
            out.push_back(space(c) ? ' ' : c);
            ++i;
            continue;
        }
        const auto semicolon = raw.substr(i, 14).find(';');
        if (semicolon == std::string_view::npos) Fail(Error::xml_malformed);
        const auto reference = raw.substr(i + 1, semicolon - 1);
        i += semicolon + 1;
        if (reference == "lt") out.push_back('<');
        else if (reference == "gt") out.push_back('>');
        else if (reference == "amp") out.push_back('&');
        else if (reference == "apos") out.push_back('\'');
        else if (reference == "quot") out.push_back('"');
        else if (reference.size() >= 2 && reference[0] == '#') {
            const bool hex = reference[1] == 'x';
            const auto digits = reference.substr(hex ? 2 : 1);
            if (digits.empty()) Fail(Error::xml_malformed);
            char32_t value = 0;
            for (const char d : digits) {
                const auto v = HexDigit(d);
                if (v < 0 || (!hex && v > 9)) Fail(Error::xml_malformed);
                value = value * (hex ? 16 : 10) + static_cast<char32_t>(v);
                if (value > 0x10ffff) Fail(Error::xml_malformed);
            }
            if (!XmlChar(value)) Fail(Error::xml_malformed);
            AppendUtf8(out, value);
        } else Fail(Error::xml_malformed); // only predefined entities exist without a DTD
    }
    return out;
}
void XmlReader::characters(std::string_view raw) {
    if (!open_.empty()) {
        // XPS markup carries no meaningful character data; only references are checked.
        for (std::size_t i = raw.find('&'); i != std::string_view::npos; i = raw.find('&', i + 1)) {
            const auto semicolon = raw.substr(i, 14).find(';');
            if (semicolon == std::string_view::npos) Fail(Error::xml_malformed);
            (void)decode(raw.substr(i, semicolon + 1));
        }
        return;
    }
    for (const char c : raw)
        if (!space(c)) Fail(Error::xml_malformed);
}
void XmlReader::startTag(Event& event) {
    ++at_;
    const auto qualified = name();
    if (open_.size() >= maximumDepth_) Fail(Error::xml_limit);
    struct Raw { std::string_view name; std::string value; };
    std::vector<Raw> raws;
    bool empty = false;
    for (;;) {
        const auto before = at_;
        skipSpace();
        if (at_ >= text_.size()) Fail(Error::xml_malformed);
        if (text_[at_] == '>') { ++at_; break; }
        if (starts("/>")) { at_ += 2; empty = true; break; }
        if (at_ == before) Fail(Error::xml_malformed);
        const auto attribute = name();
        skipSpace();
        if (at_ >= text_.size() || text_[at_] != '=') Fail(Error::xml_malformed);
        ++at_;
        skipSpace();
        if (at_ >= text_.size() || (text_[at_] != '"' && text_[at_] != '\'')) Fail(Error::xml_malformed);
        const auto quote = text_[at_++];
        const auto close = text_.find(quote, at_);
        if (close == std::string::npos) Fail(Error::xml_malformed);
        if (raws.size() >= maximumAttributes_) Fail(Error::xml_limit);
        for (const auto& other : raws)
            if (other.name == attribute) Fail(Error::xml_malformed);
        raws.push_back({attribute, decode(std::string_view(text_).substr(at_, close - at_))});
        at_ = close + 1;
    }
    const auto mark = bindings_.size();
    for (auto& raw : raws) {
        if (raw.name == "xmlns") bindings_.push_back({"", intern(std::move(raw.value))});
        else if (raw.name.starts_with("xmlns:")) {
            const auto prefix = raw.name.substr(6);
            if (prefix.empty() || raw.value.empty() || prefix == "xmlns") Fail(Error::xml_malformed);
            const auto ns = intern(std::move(raw.value));
            if ((prefix == "xml") != (ns == Ns::xml)) Fail(Error::xml_malformed);
            bindings_.push_back({prefix, ns});
        }
    }
    if (bindings_.size() > 512) Fail(Error::xml_limit);
    const auto split = [&](std::string_view full, std::string_view& local, bool element) {
        const auto colon = full.find(':');
        if (colon == std::string_view::npos) { local = full; return element ? resolve("") : Ns::none; }
        local = full.substr(colon + 1);
        if (colon == 0 || local.empty() || local.find(':') != std::string_view::npos) Fail(Error::xml_malformed);
        return resolve(full.substr(0, colon));
    };
    event.start = true;
    event.attributes.clear();
    event.ns = split(qualified, event.name, true);
    for (auto& raw : raws) {
        if (raw.name == "xmlns" || raw.name.starts_with("xmlns:")) continue;
        Attribute attribute;
        attribute.ns = split(raw.name, attribute.name, false);
        for (const auto& other : event.attributes)
            if (other.ns == attribute.ns && other.name == attribute.name) Fail(Error::xml_malformed);
        attribute.value = std::move(raw.value);
        event.attributes.push_back(std::move(attribute));
    }
    open_.push_back({qualified, mark, event.ns, event.name});
    pendingEnd_ = empty;
    rootSeen_ = true;
}
void XmlReader::endTag(Event& event) {
    event.start = false;
    event.attributes.clear();
    event.ns = open_.back().ns;
    event.name = open_.back().local;
    bindings_.resize(open_.back().bindings);
    open_.pop_back();
}
bool XmlReader::next(Event& event) {
    if (pendingEnd_) {
        pendingEnd_ = false;
        endTag(event);
        return true;
    }
    while (at_ < text_.size()) {
        const auto open = text_.find('<', at_);
        if (open != at_) {
            const auto end = open == std::string::npos ? text_.size() : open;
            characters(std::string_view(text_).substr(at_, end - at_));
            at_ = end;
            continue;
        }
        if (starts("<!--")) {
            const auto end = text_.find("-->", at_ + 4);
            if (end == std::string::npos) Fail(Error::xml_malformed);
            at_ = end + 3;
        } else if (starts("<![CDATA[")) {
            const auto end = text_.find("]]>", at_ + 9);
            if (end == std::string::npos || open_.empty()) Fail(Error::xml_malformed);
            at_ = end + 3;
        } else if (starts("<!")) {
            Fail(Lowered(std::string_view(text_).substr(at_, 9)) == "<!doctype" ? Error::xml_doctype : Error::xml_malformed);
        } else if (starts("<?")) {
            const auto end = text_.find("?>", at_ + 2);
            if (end == std::string::npos) Fail(Error::xml_malformed);
            at_ = end + 2;
        } else if (starts("</")) {
            at_ += 2;
            const auto closing = name();
            skipSpace();
            if (open_.empty() || open_.back().name != closing || at_ >= text_.size() || text_[at_] != '>') Fail(Error::xml_malformed);
            ++at_;
            endTag(event);
            return true;
        } else {
            if (rootSeen_ && open_.empty()) Fail(Error::xml_malformed);
            startTag(event);
            return true;
        }
    }
    if (!rootSeen_ || !open_.empty()) Fail(Error::xml_malformed);
    return false;
}

std::vector<std::uint32_t> MarkupReader::prefixes(std::string_view list) const {
    std::vector<std::uint32_t> out;
    for (std::size_t i = 0; i < list.size();) {
        while (i < list.size() && list[i] == ' ') ++i;
        const auto start = i;
        while (i < list.size() && list[i] != ' ') ++i;
        if (i > start) out.push_back(xml_.resolve(list.substr(start, i - start)));
    }
    return out;
}
void MarkupReader::skip() {
    Event event;
    for (std::uint32_t depth = 1; depth;) {
        if (!xml_.next(event)) Fail(Error::xml_malformed);
        if (event.start) ++depth;
        else --depth;
    }
}
bool MarkupReader::next(Event& event) {
    for (;;) {
        if (!xml_.next(event)) return false;
        if (!event.start) {
            const auto frame = frames_.back();
            frames_.pop_back();
            ignorable_.resize(frame.ignorable);
            process_.resize(frame.process);
            if (frame.transparent) continue;
            return true;
        }
        Frame frame;
        frame.ignorable = ignorable_.size();
        frame.process = process_.size();
        if (const auto* list = event.find("Ignorable", Ns::compatibility))
            for (const auto ns : prefixes(*list))
                if (std::find(ignorable_.begin(), ignorable_.end(), ns) == ignorable_.end()) ignorable_.push_back(ns);
        if (const auto* list = event.find("ProcessContent", Ns::compatibility)) {
            const std::string_view names = *list;
            for (std::size_t i = 0; i < names.size();) {
                while (i < names.size() && names[i] == ' ') ++i;
                const auto start = i;
                while (i < names.size() && names[i] != ' ') ++i;
                if (i == start) break;
                const auto one = names.substr(start, i - start);
                const auto colon = one.find(':');
                if (colon == std::string_view::npos) Fail(Error::xml_malformed);
                std::pair<std::uint32_t, std::string> entry(xml_.resolve(one.substr(0, colon)), one.substr(colon + 1));
                if (std::find(process_.begin(), process_.end(), entry) != process_.end()) continue;
                if (process_.size() >= 32) Fail(Error::xml_limit); // compared with every foreign element
                process_.push_back(std::move(entry));
            }
        }
        if (ignorable_.size() > 32) Fail(Error::xml_limit);
        const bool insideAlternate = !frames_.empty() && frames_.back().alternate;
        const auto drop = [&] {
            ignorable_.resize(frame.ignorable);
            process_.resize(frame.process);
            skip();
        };
        if (insideAlternate || event.ns == Ns::compatibility) {
            if (event.ns != Ns::compatibility) { ++unknownElements; drop(); continue; }
            if (!insideAlternate) {
                if (event.name != "AlternateContent") Fail(Error::xml_malformed);
                frame.alternate = true;
            } else {
                auto& parent = frames_.back();
                bool take = false;
                if (event.name == "Choice") {
                    const auto* wanted = event.find("Requires");
                    if (!wanted) Fail(Error::xml_malformed);
                    take = !parent.chosen;
                    if (take)
                        for (const auto ns : prefixes(*wanted)) take = take && understood(ns);
                } else if (event.name == "Fallback") take = !parent.chosen;
                else Fail(Error::xml_malformed);
                if (!take) { drop(); continue; }
                parent.chosen = true;
            }
            frame.transparent = true;
        } else if (!understood(event.ns)) {
            bool ignorable = false, process = false;
            for (const auto ns : ignorable_) ignorable = ignorable || ns == event.ns;
            for (const auto& [ns, local] : process_) process = process || (ns == event.ns && (local == "*" || local == event.name));
            if (!ignorable) ++unknownElements;
            if (!ignorable || !process) { drop(); continue; }
            frame.transparent = true;
        }
        if (const auto* list = event.find("MustUnderstand", Ns::compatibility))
            for (const auto ns : prefixes(*list))
                if (!understood(ns)) Fail(Error::unsupported_extension);
        frames_.push_back(frame);
        if (!frame.transparent) return true;
    }
}
} // namespace arken::fmt::xps::detail
