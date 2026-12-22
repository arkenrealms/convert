#include "detail.hpp"
#include <algorithm>

namespace arken::fmt::docxw {
namespace {
// Word refuses to open a package whose relationship target is not a valid URI, so
// everything doubtful stays plain text. 2083 bytes is the longest link Office keeps.
constexpr std::size_t maximumTargetBytes = 2083;

char Lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }
bool StartsWith(std::string_view text, std::string_view lowered) {
    return text.size() >= lowered.size()
        && std::equal(lowered.begin(), lowered.end(), text.begin(), [](char a, char b) { return a == Lower(b); });
}
bool Digit(char c) { return c >= '0' && c <= '9'; }
bool Alphanumeric(char c) { return Digit(c) || (Lower(c) >= 'a' && Lower(c) <= 'z'); }
bool Hex(char c) { return Digit(c) || (Lower(c) >= 'a' && Lower(c) <= 'f'); }
bool High(char c) { return static_cast<unsigned char>(c) >= 0x80; }

std::string Encode(std::string_view link, bool keepHigh) {
    static constexpr std::string_view allowed = "-._~:/?#[]@!$&'()*+,;=", digits = "0123456789ABCDEF";
    std::string out;
    bool fragment = false;
    for (std::size_t i = 0; i < link.size(); ++i) {
        const char c = link[i];
        const auto byte = static_cast<unsigned char>(c);
        bool keep = Alphanumeric(c) || (!High(c) && allowed.find(c) != std::string_view::npos) || (High(c) && keepHigh);
        if (c == '%') keep = i + 2 < link.size() && Hex(link[i + 1]) && Hex(link[i + 2]);
        if (c == '#') {
            keep = !fragment;
            fragment = true;
        }
        // C1 controls (U+0080..U+009F) are never part of a reference.
        const auto next = i + 1 < link.size() ? static_cast<unsigned char>(link[i + 1]) : 0u;
        const auto previous = i ? static_cast<unsigned char>(link[i - 1]) : 0u;
        if ((byte == 0xc2 && next >= 0x80 && next < 0xa0) || (previous == 0xc2 && byte >= 0x80 && byte < 0xa0)) keep = false;
        if (keep) {
            out.push_back(c);
            continue;
        }
        out.push_back('%');
        out.push_back(digits[byte >> 4]);
        out.push_back(digits[byte & 15]);
    }
    return out;
}
bool ValidPort(std::string_view port) {
    std::uint32_t value = 0;
    if (port.size() > 5) return false;
    for (const char c : port) {
        if (!Digit(c)) return false;
        value = value * 10 + static_cast<std::uint32_t>(c - '0');
    }
    return value <= 65535;
}
bool ValidAuthority(std::string_view authority) {
    if (const auto at = authority.rfind('@'); at != std::string_view::npos) {
        if (authority.substr(0, at).find_first_of("@[]") != std::string_view::npos) return false;
        authority.remove_prefix(at + 1);
    }
    if (!authority.empty() && authority.front() == '[') { // IPv6 literal
        const auto close = authority.find(']');
        if (close == std::string_view::npos || close < 3) return false;
        for (const char c : authority.substr(1, close - 1))
            if (!Hex(c) && c != ':' && c != '.') return false;
        const auto rest = authority.substr(close + 1);
        return authority.substr(1, close - 1).find(':') != std::string_view::npos
            && (rest.empty() || (rest.front() == ':' && ValidPort(rest.substr(1))));
    }
    const auto colon = authority.find(':');
    const auto host = authority.substr(0, colon);
    if (colon != std::string_view::npos && !ValidPort(authority.substr(colon + 1))) return false;
    if (host.empty() || host.size() > 255 || host.front() == '.' || host.find("..") != std::string_view::npos) return false;
    return std::all_of(host.begin(), host.end(),
        [](char c) { return Alphanumeric(c) || High(c) || c == '-' || c == '.' || c == '_'; });
}
}

std::string LinkTarget(std::string_view link) {
    if (link.size() > maximumTargetBytes) return {};
    const std::size_t scheme = StartsWith(link, "http://") ? 7 : StartsWith(link, "https://") ? 8 : 0;
    const bool mail = StartsWith(link, "mailto:");
    if ((!scheme && !mail) || link.size() == 7 + (scheme == 8)) return {};
    auto target = Encode(link, true);
    if (!detail::kit::EscapeXmlAttribute(target)) target = Encode(link, false); // not UTF-8, or a noncharacter
    if (target.size() > maximumTargetBytes) return {};
    if (scheme) {
        const auto rest = std::string_view(target).substr(scheme);
        if (!ValidAuthority(rest.substr(0, rest.find_first_of("/?#")))) return {};
    }
    return target;
}
} // namespace arken::fmt::docxw
