#include "text.hpp"
#include "arken_document_extraction_v1/kit.hpp"
#include <algorithm>

namespace arken::fmt::epubw::detail {
namespace kit = arken::document::v1::kit;
namespace {
constexpr std::size_t maximumLabelCharacters = 256;
constexpr std::size_t maximumLinkBytes = 8192;
constexpr std::size_t maximumMetadataBytes = 1024;
constexpr std::size_t chunkBytes = 65536;

bool Alpha(char c) noexcept { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
bool Digit(char c) noexcept { return c >= '0' && c <= '9'; }
bool Hex(char c) noexcept { return Digit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }
bool Continuation(char c) noexcept { return (static_cast<unsigned char>(c) & 0xc0) == 0x80; }
char Lower(char c) noexcept { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }
std::string Lowered(std::string_view s) {
    std::string out(s);
    std::transform(out.begin(), out.end(), out.begin(), Lower);
    return out;
}
// Characters that draw nothing: a label made only of these gives nothing to select.
bool Invisible(std::string_view text) noexcept {
    for (std::size_t i = 0; i < text.size();) {
        const auto rest = text.substr(i);
        if (rest[0] == ' ') { ++i; continue; }
        if (rest.starts_with("\xc2\xa0") || rest.starts_with("\xc2\xad")) { i += 2; continue; }  // NBSP, soft hyphen.
        if (rest.starts_with("\xe3\x80\x80") || rest.starts_with("\xef\xbb\xbf")) { i += 3; continue; } // Ideographic space, BOM.
        if (rest.size() >= 3 && rest.starts_with("\xe2\x80")) { // U+2000..U+200F, U+2028..U+202F.
            const auto last = static_cast<unsigned char>(rest[2]);
            if (last <= 0x8f || (last >= 0xa8 && last <= 0xaf)) { i += 3; continue; }
        }
        return false;
    }
    return true;
}
// [userinfo@]host[:port] with a non-empty host and a numeric port.
bool ValidAuthority(std::string_view authority) noexcept {
    if (const auto at = authority.rfind('@'); at != std::string_view::npos) {
        for (const char c : authority.substr(0, at))
            if (c == '[' || c == ']' || c == '@') return false;
        authority.remove_prefix(at + 1);
    }
    std::string_view host = authority, port;
    if (authority.starts_with('[')) {
        const auto end = authority.find(']');
        if (end == std::string_view::npos || end < 3) return false;
        for (const char c : authority.substr(1, end - 1))
            if (!Hex(c) && c != ':' && c != '.') return false;
        port = authority.substr(end + 1);
        if (!port.empty() && port.front() != ':') return false;
    } else {
        const auto colon = authority.find(':');
        host = authority.substr(0, colon);
        if (colon != std::string_view::npos) port = authority.substr(colon);
        if (host.empty() || host.front() == '.' || host.find("..") != std::string_view::npos) return false;
        for (const char c : host)
            if (!Alpha(c) && !Digit(c) && c != '.' && c != '-' && c != '_' && static_cast<unsigned char>(c) < 0x80) return false;
    }
    if (port.size() > 6) return false;
    std::uint32_t number = 0;
    for (std::size_t i = 1; i < port.size(); ++i) {
        if (!Digit(port[i])) return false;
        number = number * 10 + static_cast<std::uint32_t>(port[i] - '0');
    }
    return number <= 65535;
}
int Number(std::string_view digits) noexcept {
    int value = 0;
    for (const char c : digits) {
        if (!Digit(c)) return -1;
        value = value * 10 + (c - '0');
    }
    return value;
}
}

bool HasText(const Runs& runs) noexcept {
    for (const auto& run : runs)
        for (const char c : run.text)
            if (!IsSpace(c) && c != '\n') return true;
    return false;
}

std::uint64_t Sink::text(std::string_view value) {
    std::uint64_t replaced = 0;
    while (!value.empty()) { // In chunks, so that the budget is checked before escaping can grow far.
        auto take = std::min(value.size(), chunkBytes);
        if (take < value.size()) {
            for (int i = 0; i < 3 && Continuation(value[take]); ++i) --take;
        }
        reserve(take);
        replaced += kit::AppendXmlText(body_, value.substr(0, take));
        reserve(0);
        value.remove_prefix(take);
    }
    return replaced;
}
void Sink::attribute(std::string_view value) {
    reserve(value.size());
    kit::AppendXmlAttribute(body_, value);
    reserve(0);
}
std::string Sink::take(std::uint64_t extra) {
    reserve(extra);
    used_ += extra + body_.size();
    auto out = std::move(body_);
    body_.clear();
    return out;
}

std::optional<Link> AdmitLink(std::string_view raw) {
    while (!raw.empty() && (IsSpace(raw.front()) || raw.front() == '\n')) raw.remove_prefix(1);
    while (!raw.empty() && (IsSpace(raw.back()) || raw.back() == '\n')) raw.remove_suffix(1);
    if (raw.empty() || raw.size() > maximumLinkBytes) return std::nullopt;
    const auto colon = raw.find(':');
    if (colon == std::string_view::npos || colon > 6) return std::nullopt;
    const auto scheme = Lowered(raw.substr(0, colon));
    const bool hierarchical = scheme == "http" || scheme == "https" || scheme == "ftp";
    if (!hierarchical && scheme != "mailto" && scheme != "tel") return std::nullopt;
    std::size_t opaque = colon + 1; // Where brackets and spaces need percent-encoding.
    if (hierarchical) {
        if (raw.substr(colon + 1, 2) != "//") return std::nullopt;
        const auto start = colon + 3;
        opaque = std::min(raw.size(), raw.find_first_of("/?#", start));
        if (!ValidAuthority(raw.substr(start, opaque - start))) return std::nullopt;
    } else if (opaque == raw.size()) {
        return std::nullopt;
    }
    if (!kit::EscapeXmlAttribute(raw)) return std::nullopt; // Not UTF-8, or a character XML cannot carry.
    constexpr std::string_view digits = "0123456789ABCDEF";
    Link link;
    link.target.reserve(raw.size());
    bool fragment = false;
    for (std::size_t i = 0; i < raw.size(); ++i) {
        const char c = raw[i];
        const auto byte = static_cast<unsigned char>(c);
        if (byte < 0x20 || byte == 0x7f) return std::nullopt;
        bool encode = false;
        if (c == '%') encode = !(i + 2 < raw.size() && Hex(raw[i + 1]) && Hex(raw[i + 2]));
        else if (c == '#') { encode = fragment; fragment = true; }
        else if (c == '[' || c == ']') encode = i >= opaque;
        else encode = std::string_view(" \"<>\\^`{|}").find(c) != std::string_view::npos;
        if (!encode) { link.target.push_back(c); continue; }
        link.normalized = true;
        link.target.push_back('%');
        link.target.push_back(digits[byte >> 4]);
        link.target.push_back(digits[byte & 15]);
    }
    return link;
}

Label MakeLabel(const Runs& runs) {
    std::string raw; // Enough bytes for the characters kept, whatever white space is between them.
    bool space = true, cut = false;
    std::size_t characters = 0;
    for (const auto& run : runs) {
        for (const char c : run.text) {
            if (IsSpace(c) || c == '\n') {
                if (!space) { raw.push_back(' '); ++characters; }
                space = true;
                continue;
            }
            if (!Continuation(c)) ++characters;
            if (characters > maximumLabelCharacters || raw.size() >= maximumLabelCharacters * 4) { cut = true; break; }
            raw.push_back(c);
            space = false;
        }
        if (cut) break;
    }
    while (!raw.empty() && raw.back() == ' ') raw.pop_back();
    // Make it XML text by the document kit's rule (replacements are counted where the heading itself is written).
    std::string clean;
    for (std::size_t i = 0; i < raw.size();) {
        std::size_t end = i + 1;
        while (end < raw.size() && end - i < 4 && Continuation(raw[end])) ++end;
        const auto piece = std::string_view(raw).substr(i, end - i);
        clean += kit::EscapeXmlText(piece) ? piece : std::string_view("\xef\xbf\xbd");
        i = end;
    }
    Label label;
    if (Invisible(clean)) return label;
    label.text = std::move(clean);
    label.shortened = cut;
    if (cut) label.text += "\xe2\x80\xa6";
    return label;
}

std::string Escaped(std::string_view text) {
    std::string out;
    kit::AppendXmlAttribute(out, text);
    return out;
}
std::optional<std::string> MetadataText(std::string_view raw) {
    if (raw.size() > maximumMetadataBytes || !kit::EscapeXmlText(raw)) return std::nullopt;
    std::string out;
    for (const char c : raw) {
        if (IsSpace(c) || c == '\n') {
            if (!out.empty() && out.back() != ' ') out.push_back(' ');
        } else {
            out.push_back(c);
        }
    }
    if (!out.empty() && out.back() == ' ') out.pop_back();
    if (out.empty() || Invisible(out)) return std::nullopt;
    return out;
}
bool ValidLanguage(std::string_view tag) noexcept {
    if (tag.size() > 35) return false;
    std::size_t index = 0;
    while (true) {
        const auto dash = tag.find('-');
        const auto part = tag.substr(0, dash);
        if (part.empty() || part.size() > 8 || (index == 0 && (part.size() < 2 || part.size() > 3))) return false;
        for (const char c : part)
            if (!Alpha(c) && (index == 0 || !Digit(c))) return false;
        if (dash == std::string_view::npos) return part.size() > 1; // A singleton introduces something.
        tag.remove_prefix(dash + 1);
        ++index;
    }
}
bool RightToLeft(std::string_view tag) {
    const auto lowered = Lowered(tag);
    const std::string_view view(lowered);
    for (std::size_t start = view.find('-'); start != std::string_view::npos;) { // An explicit script decides.
        const auto end = view.find('-', start + 1);
        const auto part = view.substr(start + 1, end == std::string_view::npos ? end : end - start - 1);
        if (part.size() == 1) break;
        if (part.size() == 4 && Alpha(part[0]))
            return part == "arab" || part == "hebr" || part == "syrc" || part == "thaa" || part == "nkoo" || part == "adlm";
        start = end;
    }
    const auto primary = view.substr(0, view.find('-'));
    for (const std::string_view rtl : {"ar", "arc", "ckb", "dv", "fa", "he", "iw", "ps", "sd", "syr", "ug", "ur", "yi"})
        if (primary == rtl) return true;
    return false;
}
bool ValidTimestamp(std::string_view t) noexcept {
    if (t.size() != 20 || t[4] != '-' || t[7] != '-' || t[10] != 'T' || t[13] != ':' || t[16] != ':' || t[19] != 'Z') return false;
    const int year = Number(t.substr(0, 4)), month = Number(t.substr(5, 2)), day = Number(t.substr(8, 2));
    const int hour = Number(t.substr(11, 2)), minute = Number(t.substr(14, 2)), second = Number(t.substr(17, 2));
    if (year < 1 || month < 1 || month > 12 || day < 1 || hour < 0 || hour > 23 || minute < 0 || minute > 59 || second < 0 || second > 59) return false;
    constexpr int days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    const bool leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
    return day <= days[month - 1] + (month == 2 && leap ? 1 : 0);
}
bool ValidCodeLanguage(std::string_view language) noexcept {
    if (language.empty() || language.size() > 32) return false;
    return std::all_of(language.begin(), language.end(), [](char c) {
        return Alpha(c) || Digit(c) || std::string_view("_+.#-").find(c) != std::string_view::npos;
    });
}
}
