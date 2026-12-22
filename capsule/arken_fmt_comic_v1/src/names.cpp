#include "detail.hpp"
#include <algorithm>
#include <array>

namespace arken::fmt::comic {
namespace {
bool Digit(char c) { return c >= '0' && c <= '9'; }
bool Separator(char c) { return c == '/' || c == '\\'; }
unsigned Fold(char c) { return static_cast<unsigned char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c); }
int CompareSegment(std::string_view a, std::string_view b) {
    std::size_t i = 0, j = 0;
    while (i < a.size() && j < b.size()) {
        if (Digit(a[i]) && Digit(b[j])) {
            while (i < a.size() && a[i] == '0') ++i;
            while (j < b.size() && b[j] == '0') ++j;
            auto endA = i, endB = j;
            while (endA < a.size() && Digit(a[endA])) ++endA;
            while (endB < b.size() && Digit(b[endB])) ++endB;
            if (endA - i != endB - j) return endA - i < endB - j ? -1 : 1;
            if (const int order = a.substr(i, endA - i).compare(b.substr(j, endB - j))) return order;
            i = endA;
            j = endB;
            continue;
        }
        if (Fold(a[i]) != Fold(b[j])) return Fold(a[i]) < Fold(b[j]) ? -1 : 1;
        ++i;
        ++j;
    }
    if (i < a.size() || j < b.size()) return i < a.size() ? 1 : -1;
    return a.compare(b); // equal but for case or leading zeros: a total order keeps directories together
}
}

bool NaturalLess(std::string_view a, std::string_view b) noexcept {
    std::size_t i = 0, j = 0;
    for (;;) {
        auto endA = i, endB = j;
        while (endA < a.size() && !Separator(a[endA])) ++endA;
        while (endB < b.size() && !Separator(b[endB])) ++endB;
        if (const int order = CompareSegment(a.substr(i, endA - i), b.substr(j, endB - j))) return order < 0;
        const bool moreA = endA < a.size(), moreB = endB < b.size();
        if (!moreA || !moreB) return moreA != moreB ? moreB : a < b;
        i = endA + 1;
        j = endB + 1;
    }
}

namespace detail {
void Fail(std::string code, std::string message) { throw Reject{std::move(code), std::move(message)}; }

bool StartsWith(Bytes b, std::string_view text, std::uint64_t at) noexcept {
    if (at > b.size() || text.size() > b.size() - at) return false;
    for (std::size_t i = 0; i < text.size(); ++i)
        if (U8(b, at + i) != static_cast<std::uint8_t>(text[i])) return false;
    return true;
}

bool ValidUtf8(std::string_view s) noexcept {
    for (std::size_t i = 0; i < s.size();) {
        const auto c = static_cast<std::uint8_t>(s[i]);
        if (c < 0x80) { ++i; continue; }
        const std::size_t extra = c >= 0xf0 ? 3 : c >= 0xe0 ? 2 : 1;
        if (c < 0xc2 || c > 0xf4 || s.size() - i <= extra) return false;
        std::uint32_t code = c & (0x3fu >> extra);
        for (std::size_t k = 1; k <= extra; ++k) {
            const auto next = static_cast<std::uint8_t>(s[i + k]);
            if ((next & 0xc0) != 0x80) return false;
            code = code << 6 | (next & 0x3fu);
        }
        if ((extra == 2 && code < 0x800) || (extra == 3 && code < 0x10000) || code > 0x10ffff || (code >= 0xd800 && code < 0xe000)) return false;
        i += extra + 1;
    }
    return true;
}

std::string Lower(std::string_view text) {
    std::string out(text);
    for (auto& c : out) c = static_cast<char>(Fold(c));
    return out;
}

std::string_view BaseName(std::string_view name) noexcept {
    const auto at = name.find_last_of("/\\");
    return at == std::string_view::npos ? name : name.substr(at + 1);
}

std::string Quoted(std::string_view name) {
    constexpr std::size_t longest = 120;
    const bool utf8 = ValidUtf8(name);
    std::string prefix;
    if (name.size() > longest) {
        name.remove_prefix(name.size() - longest);
        while (utf8 && !name.empty() && (static_cast<std::uint8_t>(name.front()) & 0xc0) == 0x80) name.remove_prefix(1);
        prefix = "...";
    }
    std::string out = "'" + prefix;
    for (std::size_t i = 0; i < name.size(); ++i) {
        const auto u = static_cast<std::uint8_t>(name[i]);
        // C1 controls are 0xC2 0x80..0x9F in UTF-8.
        const bool c1 = utf8 && u == 0xc2 && i + 1 < name.size() && static_cast<std::uint8_t>(name[i + 1]) < 0xa0;
        if (c1) ++i;
        out += u < 0x20 || u == 0x7f || c1 || (u >= 0x80 && !utf8) ? '?' : name[i];
    }
    return out + "'";
}

Role Classify(std::string_view name) {
    const auto lowered = Lower(name);
    const auto base = BaseName(lowered);
    if (lowered.starts_with("__macosx/") || lowered.find("/__macosx/") != std::string::npos || base.starts_with("._")
        || base == ".ds_store" || base == "thumbs.db" || base == "desktop.ini")
        return Role::systemFile;
    if (base == "comicinfo.xml") return Role::comicInfo;
    const auto dot = base.rfind('.');
    if (dot == std::string_view::npos) return Role::other;
    const auto extension = base.substr(dot + 1);
    constexpr std::array<std::string_view, 21> images{"jpg", "jpeg", "jpe", "jfif", "jif", "png", "gif", "webp", "bmp", "dib", "tif",
        "tiff", "avif", "heic", "heif", "jxl", "jp2", "j2k", "jpf",
        "svg", "svgz"};
    if (std::find(images.begin(), images.end(), extension) != images.end()) return Role::page;
    constexpr std::array<std::string_view, 8> companions{"xml", "txt", "nfo", "json", "acbf", "sfv", "md5", "url"};
    return std::find(companions.begin(), companions.end(), extension) != companions.end() ? Role::companion : Role::other;
}
} // namespace detail
} // namespace arken::fmt::comic
