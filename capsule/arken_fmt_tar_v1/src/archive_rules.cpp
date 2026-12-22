#include "arken_fmt_tar_v1/archive_rules.hpp"
#include <algorithm>

namespace arken::fmt::archive_rules {
bool IsUtf8(std::string_view text) noexcept {
    std::size_t at = 0;
    const auto byte = [&](std::size_t i) { return static_cast<unsigned char>(text[i]); };
    while (at < text.size()) {
        const unsigned lead = byte(at);
        if (lead < 0x80) { ++at; continue; }
        std::size_t extra = 0;
        unsigned low = 0x80, high = 0xbf;
        if (lead >= 0xc2 && lead <= 0xdf) extra = 1;
        else if (lead >= 0xe0 && lead <= 0xef) {
            extra = 2;
            if (lead == 0xe0) low = 0xa0;
            if (lead == 0xed) high = 0x9f;
        } else if (lead >= 0xf0 && lead <= 0xf4) {
            extra = 3;
            if (lead == 0xf0) low = 0x90;
            if (lead == 0xf4) high = 0x8f;
        } else return false;
        if (text.size() - at <= extra) return false;
        if (byte(at + 1) < low || byte(at + 1) > high) return false;
        for (std::size_t i = 2; i <= extra; ++i)
            if ((byte(at + i) & 0xc0) != 0x80) return false;
        at += extra + 1;
    }
    return true;
}
bool IsAscii(std::string_view text) noexcept {
    return std::all_of(text.begin(), text.end(), [](char c) { return static_cast<unsigned char>(c) < 0x80; });
}
PathError CheckPath(std::string_view path) noexcept {
    if (path.empty()) return PathError::empty;
    if (path.size() > maximumPathBytes) return PathError::too_long;
    if (!IsUtf8(path)) return PathError::invalid_utf8;
    for (std::size_t i = 0; i < path.size(); ++i) {
        const auto c = static_cast<unsigned char>(path[i]);
        if (c < 0x20 || c == 0x7f) return PathError::control_character;
        if (c == 0xc2 && static_cast<unsigned char>(path[i + 1]) < 0xa0) return PathError::control_character;
        if (c == '\\') return PathError::backslash;
    }
    if (path.front() == '/') return PathError::absolute;
    if (path.size() >= 2 && path[1] == ':' && ((path[0] >= 'a' && path[0] <= 'z') || (path[0] >= 'A' && path[0] <= 'Z')))
        return PathError::drive_prefix;
    std::size_t segments = 0, start = 0;
    while (start <= path.size()) {
        const auto end = std::min(path.find('/', start), path.size());
        const auto segment = path.substr(start, end - start);
        if (segment.empty()) return PathError::empty;
        if (segment == ".") return PathError::dot_segment;
        if (segment == "..") return PathError::parent_segment;
        if (++segments > maximumPathSegments) return PathError::too_long;
        start = end + 1;
    }
    return PathError::none;
}
bool CheckLinkTarget(std::string_view target) noexcept {
    return !target.empty() && target.size() <= maximumPathBytes && target.find('\0') == std::string_view::npos && IsUtf8(target);
}
TreeError CheckTree(const std::vector<arken::file_conversion::v1::models::ArchiveEntry>& entries) {
    using arken::file_conversion::v1::models::ArchiveEntryKind;
    std::vector<const arken::file_conversion::v1::models::ArchiveEntry*> order;
    order.reserve(entries.size());
    for (const auto& entry : entries) order.push_back(&entry);
    // '/' sorts before every other character, so an entry is followed directly by its descendants.
    std::sort(order.begin(), order.end(), [](const auto* a, const auto* b) {
        const auto rank = [](char c) { return c == '/' ? 0u : static_cast<unsigned>(static_cast<unsigned char>(c)) + 1u; };
        return std::lexicographical_compare(a->path.begin(), a->path.end(), b->path.begin(), b->path.end(),
            [&](char x, char y) { return rank(x) < rank(y); });
    });
    for (std::size_t i = 1; i < order.size(); ++i) {
        const std::string_view above = order[i - 1]->path, path = order[i]->path;
        if (above == path) return TreeError::duplicate;
        if (order[i - 1]->kind != ArchiveEntryKind::directory && path.size() > above.size() && path[above.size()] == '/' && path.starts_with(above))
            return TreeError::conflict;
    }
    return TreeError::none;
}
} // namespace arken::fmt::archive_rules
